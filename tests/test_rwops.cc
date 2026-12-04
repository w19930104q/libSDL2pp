#include <algorithm>
#include <streambuf>
#include <vector>

#include <SDL_main.h>

#include <SDL2pp/Exception.hh>
#include <SDL2pp/ContainerRWops.hh>
#include <SDL2pp/StreamRWops.hh>
#include <SDL2pp/RWops.hh>

#include "testing.h"

using namespace SDL2pp;

class TestRWopsError : public std::runtime_error {
public:
	explicit TestRWopsError(const std::string& message) : std::runtime_error(message) {
	}
};

class FaultyRWops : public CustomRWops {
public:
	enum class FaultPoint {
		None,
		Size,
		Seek,
		Read,
		Write,
		Close,
	};

private:
	FaultPoint fault_point_;
public:
	static int total_close_count;

	void MaybeFail(FaultPoint point) {
		if (fault_point_ == point) {
			fault_point_ = FaultPoint::None;
			throw TestRWopsError("injected RWops failure");
		}
	}

public:
	explicit FaultyRWops(FaultPoint fault_point) : fault_point_(fault_point) {
	}

	Sint64 Size() override {
		ResetOperationProgress();
		MaybeFail(FaultPoint::Size);
		return 6;
	}

	Sint64 Seek(Sint64, int) override {
		ResetOperationProgress();
		MaybeFail(FaultPoint::Seek);
		return 2;
	}

	size_t Read(void*, size_t size, size_t) override {
		ResetOperationProgress();
		SetOperationProgress(3);
		MaybeFail(FaultPoint::Read);
		SetOperationProgress(0);
		return size == 0 ? 0 : 1;
	}

	size_t Write(const void*, size_t, size_t) override {
		ResetOperationProgress();
		SetOperationProgress(5);
		MaybeFail(FaultPoint::Write);
		SetOperationProgress(0);
		return 1;
	}

	int Close() override {
		++total_close_count;
		MaybeFail(FaultPoint::Close);
		return 0;
	}
};

int FaultyRWops::total_close_count = 0;

class ShortWriteStreambuf : public std::streambuf {
private:
	std::streambuf* underlying_;
	int remaining_full_writes_;

public:
	ShortWriteStreambuf(std::streambuf* underlying, int remaining_full_writes)
		: underlying_(underlying), remaining_full_writes_(remaining_full_writes) {
	}

protected:
	std::streamsize xsputn(const char* data, std::streamsize size) override {
		if (remaining_full_writes_ == 0)
			return 0;

		--remaining_full_writes_;
		return underlying_->sputn(data, size);
	}

	int overflow(int ch) override {
		if (remaining_full_writes_ == 0)
			return traits_type::eof();

		--remaining_full_writes_;
		return underlying_->sputc(static_cast<char>(ch));
	}

	pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
		return underlying_->pubseekoff(off, dir, which);
	}

	pos_type seekpos(pos_type pos, std::ios_base::openmode which) override {
		return underlying_->pubseekpos(pos, which);
	}
};

class PartialReadFaultStreambuf : public std::streambuf {
private:
	std::streambuf* underlying_;
	std::streamsize bytes_before_failure_;
	std::streamsize bytes_read_ = 0;
	pos_type position_ = 0;

public:
	PartialReadFaultStreambuf(std::streambuf* underlying, std::streamsize bytes_before_failure)
		: underlying_(underlying), bytes_before_failure_(bytes_before_failure) {
	}

	std::streamsize BytesRead() const {
		return bytes_read_;
	}

protected:
	std::streamsize xsgetn(char* data, std::streamsize size) override {
		std::streamsize to_read = std::min(size, bytes_before_failure_);
		std::streamsize read = underlying_->sgetn(data, to_read);
		bytes_read_ += read;
		position_ += read;
		bytes_before_failure_ -= read;

		if (bytes_before_failure_ == 0) {
			bytes_before_failure_ = -1;
			throw TestRWopsError("injected decryption failure");
		}

		return read;
	}

	pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
		if (dir == std::ios_base::cur && off == 0)
			return position_;
		return underlying_->pubseekoff(off, dir, which);
	}

	pos_type seekpos(pos_type pos, std::ios_base::openmode which) override {
		if (which & std::ios_base::in) {
			position_ = pos;
			return pos;
		}
		return underlying_->pubseekpos(pos, which);
	}
};

class PartialWriteFaultStreambuf : public std::streambuf {
private:
	std::streambuf* underlying_;
	std::streamsize capacity_;
	pos_type position_ = 0;

public:
	PartialWriteFaultStreambuf(std::streambuf* underlying, std::streamsize capacity)
		: underlying_(underlying), capacity_(capacity) {
	}

protected:
	std::streamsize xsputn(const char* data, std::streamsize size) override {
		std::streamsize written = std::min(size, capacity_);
		underlying_->sputn(data, written);
		capacity_ -= written;
		position_ += written;

		if (written < size)
			throw TestRWopsError("injected encryption failure");

		return written;
	}

	pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode) override {
		if (dir == std::ios_base::cur && off == 0)
			return position_;
		return pos_type(off_type(-1));
	}

	pos_type seekpos(pos_type pos, std::ios_base::openmode) override {
		position_ = pos;
		return pos;
	}
};

BEGIN_TEST(int, char*[])
	// First check our custom ContainerRWops, not touching
	// SDL-provided RWops services
	{
		std::vector<char> buffer = { 'a', 'b', 'c', 'd' };

		RWops rw((ContainerRWops<std::vector<char>>(buffer)));

		{
			// Initial position
			EXPECT_TRUE(rw.Tell() == 0);
		}

		{
			// Size
			EXPECT_TRUE(rw.Size() == 4);
		}

		{
			// Seeks
			EXPECT_TRUE(rw.Seek(0, RW_SEEK_SET) == 0);
			EXPECT_TRUE(rw.Tell() == 0);
			EXPECT_TRUE(rw.Seek(1, RW_SEEK_SET) == 1);
			EXPECT_TRUE(rw.Tell() == 1);
			EXPECT_TRUE(rw.Seek(1, RW_SEEK_CUR) == 2);
			EXPECT_TRUE(rw.Tell() == 2);
			EXPECT_TRUE(rw.Seek(-1, RW_SEEK_END) == 3);
			EXPECT_TRUE(rw.Tell() == 3);
		}

		{
			// Read via C++
			EXPECT_TRUE(rw.Seek(0, RW_SEEK_SET) == 0);

			char buf[4] = {0};
			EXPECT_TRUE(rw.Read(buf, 1, 4) == 4);
			EXPECT_TRUE(buf[0] == 'a' && buf[3] == 'd');

			// Position after read
			EXPECT_TRUE(rw.Tell() == 4);
		}

		{
			// Read via C++
			EXPECT_TRUE(rw.Seek(0, RW_SEEK_SET) == 0);

			char buf[4] = {0};
			EXPECT_TRUE(rw.Read(buf, 4, 1) == 1);
			EXPECT_TRUE(buf[0] == 'a' && buf[3] == 'd');

			// Position after read
			EXPECT_TRUE(rw.Tell() == 4);
			EXPECT_TRUE(rw.Size() == 4);
		}

		{
			// Read via SDL
			EXPECT_TRUE(SDL_RWseek(rw.Get(), 0, RW_SEEK_SET) == 0);

			char buf[4] = {0};
			EXPECT_TRUE(SDL_RWread(rw.Get(), buf, 1, 4) == 4);
			EXPECT_TRUE(buf[0] == 'a' && buf[3] == 'd');

			// Position after read
			EXPECT_TRUE(SDL_RWtell(rw.Get()) == 4);
			EXPECT_TRUE(SDL_RWsize(rw.Get()) == 4);
		}

		{
			// Overread
			EXPECT_TRUE(rw.Seek(0, RW_SEEK_SET) == 0);

			char buf[6] = {0};
			EXPECT_TRUE(SDL_RWread(rw.Get(), buf, 3, 2) == 1);
			rw.Seek(0, RW_SEEK_SET);
			EXPECT_TRUE(SDL_RWread(rw.Get(), buf, 2, 3) == 2);
		}

		{
			// Write
			EXPECT_TRUE(rw.Seek(0, RW_SEEK_SET) == 0);

			char buf[2] = {'1', '2'};
			EXPECT_TRUE(rw.Write(buf, 1, 2) == 2);
			EXPECT_TRUE(rw.Write(buf, 2, 1) == 1);
			EXPECT_TRUE(SDL_RWwrite(rw.Get(), buf, 1, 2) == 2);
			EXPECT_TRUE(SDL_RWwrite(rw.Get(), buf, 2, 1) == 1);

			EXPECT_TRUE(rw.Tell() == 8);
			EXPECT_TRUE(buffer.size() == 8);
			EXPECT_TRUE(buffer == std::vector<char>({'1', '2', '1', '2', '1', '2', '1', '2'}));
			EXPECT_TRUE(rw.Size() == 8);
		}

		{
			// Write past EOF
			char buf[2] = {'x', 'y'};
			EXPECT_TRUE(rw.Seek(100, RW_SEEK_SET) == 100);

			EXPECT_TRUE(rw.Write(buf, 1, 2) == 2);
			EXPECT_TRUE(rw.Tell() == 102);
			EXPECT_TRUE(buffer.size() == 102);
			EXPECT_TRUE(buffer[99] == '\0');
			EXPECT_TRUE(buffer[100] == 'x');
			EXPECT_TRUE(buffer[101] == 'y');
			EXPECT_TRUE(rw.Size() == 102);
		}

		{
			// Test moving
			RWops rw1(std::move(rw));
			rw1.Close();
		}
	}

	// Short test for ContainerRWops
	{
		{
			const std::vector<char> buffer = { 'a', 'b', 'c', 'd' };

			RWops rw((ContainerRWops<const std::vector<char>>(buffer)));

			{
				// Read via C++
				EXPECT_TRUE(rw.Seek(0, RW_SEEK_SET) == 0);

				char buf[4] = {0};
				EXPECT_TRUE(rw.Read(buf, 1, 4) == 4);
				EXPECT_TRUE(buf[0] == 'a' && buf[3] == 'd');

				// Position after read
				EXPECT_TRUE(rw.Tell() == 4);
			}

			{
				// Write to const container fails
				char buf[4] = {0};

				EXPECT_TRUE(rw.Write(buf, 1, 4) == 0);
				EXPECT_TRUE(rw.Write(buf, 4, 1) == 0);
			}
		}

		{
			std::vector<char> vec;

			RWops rw((ContainerRWops<std::vector<char>>(vec)));

			{
				// Write to non-const container
				char buf[4] = {'a', 'b', 'c', 'd'};

				EXPECT_TRUE(rw.Write(buf, 1, 4) == 4);
				EXPECT_TRUE(rw.Write(buf, 4, 1) == 1);

				EXPECT_TRUE(rw.Seek(2, RW_SEEK_SET) == 2);
				EXPECT_TRUE(rw.Write(buf, 2, 2) == 2);

				EXPECT_TRUE(vec.size() == 8);
				EXPECT_TRUE(std::string(vec.data(), 8) == "ababcdcd");
			}
		}
	}

	// Test for StreamRWops
	{
		{
			// write test

			std::stringstream test;
			RWops rw((StreamRWops<std::ostream>(test)));

			EXPECT_EQUAL(rw.Size(), 0);

			char buf[4] = { 'a', 'b', 'c', 'd' };
			EXPECT_TRUE(rw.Write(buf, 1, 4) == 4);

			EXPECT_EQUAL(rw.Size(), 4);

			EXPECT_TRUE(rw.Seek(0, RW_SEEK_CUR) == 4);

			EXPECT_TRUE(rw.Seek(2, RW_SEEK_SET) == 2);

			EXPECT_TRUE(rw.Write(buf, 1, 4) == 4);

			EXPECT_EQUAL(rw.Size(), 6);

			EXPECT_EQUAL(test.str(), "ababcd");
		}

		{
			// read test

			std::stringstream test("abcdef");
			RWops rw((StreamRWops<std::istream>(test)));

			EXPECT_EQUAL(rw.Size(), 6);

			char buf[4];
			EXPECT_EQUAL(rw.Read(buf, 1, 4), 4UL);

			EXPECT_EQUAL(std::string(buf, 4), "abcd");

			EXPECT_EQUAL(rw.Seek(0, RW_SEEK_CUR), 4);

			EXPECT_EQUAL(rw.Seek(2, RW_SEEK_SET), 2);

			EXPECT_EQUAL(rw.Read(buf, 1, 4), 4UL);

			EXPECT_EQUAL(std::string(buf, 4), "cdef");

			// short read
			EXPECT_EQUAL(rw.Seek(4, RW_SEEK_SET), 4);

			EXPECT_EQUAL(rw.Read(buf, 1, 4), 2UL);

			EXPECT_EQUAL(std::string(buf, 2), "ef");

			// short object read
			EXPECT_EQUAL(rw.Seek(4, RW_SEEK_SET), 4);

			EXPECT_EQUAL(rw.Read(buf, 4, 1), 0UL);

			EXPECT_EQUAL(rw.Seek(0, RW_SEEK_CUR), 4);

			// read end
			EXPECT_EQUAL(rw.Read(buf, 1, 2), 2UL);

			EXPECT_EQUAL(std::string(buf, 2), "ef");

			EXPECT_EQUAL(rw.Size(), 6);
		}
	}

	// SDL file read test
	{
		// Per-operation fault injection: preserve the original exception,
		// progress, position and close ownership.
		auto expect_failure = [&](RWops& rw, RWops::Operation operation, Sint64 progress, const std::function<void()>& operation_func) {
			bool caught = false;
			try {
				operation_func();
			} catch (TestRWopsError& e) {
				caught = true;
				EXPECT_EQUAL(std::string(e.what()), std::string("injected RWops failure"));
			}
			EXPECT_TRUE(caught);
			EXPECT_TRUE(rw.HasFailure());
			EXPECT_TRUE(rw.FailedOperation() == operation);
			EXPECT_EQUAL(rw.LastOperationProgress(), progress);

			// Until recovery, operations are rejected without invoking the adapter.
			char ignored[4];
			EXPECT_TRUE(SDL_RWseek(rw.Get(), 0, RW_SEEK_SET) == -1);
			EXPECT_TRUE(SDL_RWread(rw.Get(), ignored, 1, sizeof(ignored)) == 0);
			EXPECT_TRUE(SDL_RWwrite(rw.Get(), ignored, 1, sizeof(ignored)) == 0);

			bool blocked_cpp_call_threw = false;
			try {
				rw.Seek(0, RW_SEEK_SET);
			} catch (TestRWopsError&) {
				blocked_cpp_call_threw = true;
			}
			EXPECT_TRUE(blocked_cpp_call_threw);
			EXPECT_TRUE(rw.HasFailure());

			rw.RecoverFromFailure();
			EXPECT_TRUE(!rw.HasFailure());
			EXPECT_EQUAL(rw.LastOperationProgress(), 0L);
		};

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Size);
			RWops rw(std::move(faulty));

			expect_failure(rw, RWops::Operation::Size, 0, [&]() { rw.Size(); });

			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Close);
			RWops rw(std::move(faulty));

			EXPECT_TRUE(SDL_RWclose(rw.Get()) == -1);
			EXPECT_TRUE(rw.HasFailure());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);

			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Seek);
			RWops rw(std::move(faulty));

			expect_failure(rw, RWops::Operation::Seek, 0, [&]() { rw.Seek(0, RW_SEEK_SET); });

			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Read);
			RWops rw(std::move(faulty));

			char buffer[8];
			expect_failure(rw, RWops::Operation::Read, 3, [&]() { rw.Read(buffer, 4, 2); });

			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Read);
			RWops rw(std::move(faulty));

			char buffer[8];
			bool caught = false;
			try {
				rw.Read(buffer, 4, 2);
			} catch (TestRWopsError&) {
				caught = true;
			}
			EXPECT_TRUE(caught);
			EXPECT_EQUAL(rw.LastOperationProgress(), 3L);

			RWops moved(std::move(rw));
			EXPECT_TRUE(moved.HasFailure());
			EXPECT_TRUE(moved.FailedOperation() == RWops::Operation::Read);
			EXPECT_EQUAL(moved.LastOperationProgress(), 3L);
			EXPECT_TRUE(rw.Get() == nullptr);

			moved.RecoverFromFailure();
			EXPECT_NO_EXCEPTION(moved.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Write);
			RWops rw(std::move(faulty));

			char buffer[8] = {0};
			expect_failure(rw, RWops::Operation::Write, 5, [&]() { rw.Write(buffer, 4, 2); });

			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::None);
			RWops rw(std::move(faulty));

			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Close);
			RWops rw(std::move(faulty));

			EXPECT_EXCEPTION(rw.Close(), TestRWopsError);
			EXPECT_TRUE(rw.HasFailure());
			EXPECT_TRUE(rw.FailedOperation() == RWops::Operation::Close);

			// Close has already released the handle; it must not run again.
			EXPECT_NO_EXCEPTION(rw.Close());
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			FaultyRWops::total_close_count = 0;
			FaultyRWops faulty(FaultyRWops::FaultPoint::Close);
			{
				RWops rw(std::move(faulty));
			}
			EXPECT_EQUAL(FaultyRWops::total_close_count, 1);
		}

		{
			std::stringstream output;
			ShortWriteStreambuf short_buffer(output.rdbuf(), 1);
			std::ostream stream(&short_buffer);
			RWops rw((StreamRWops<std::ostream>(stream)));

			char buffer[8] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
			EXPECT_EQUAL(rw.Write(buffer, 4, 2), 1UL);
			EXPECT_EQUAL(rw.LastOperationProgress(), 4L);
			EXPECT_EQUAL(output.str(), std::string("abcd"));

			EXPECT_NO_EXCEPTION(rw.Close());
		}

		{
			std::stringstream output;
			ShortWriteStreambuf short_buffer(output.rdbuf(), 1);
			std::ostream stream(&short_buffer);
			RWops rw((StreamRWops<std::ostream>(stream)));

			char buffer[8] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
			EXPECT_EQUAL(SDL_RWwrite(rw.Get(), buffer, 4, 2), 1UL);
			EXPECT_EQUAL(rw.LastOperationProgress(), 4L);

			EXPECT_NO_EXCEPTION(rw.Close());
		}

		{
			std::stringstream output;
			PartialWriteFaultStreambuf fault_buffer(output.rdbuf(), 3);
			std::ostream stream(&fault_buffer);
			stream.exceptions(std::ios_base::badbit);
			RWops rw((StreamRWops<std::ostream>(stream)));

			char buffer[8] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
			bool caught = false;
			try {
				rw.Write(buffer, 4, 2);
			} catch (TestRWopsError& e) {
				caught = true;
				EXPECT_EQUAL(std::string(e.what()), std::string("injected encryption failure"));
			}

			EXPECT_TRUE(caught);
			EXPECT_TRUE(rw.HasFailure());
			EXPECT_TRUE(rw.FailedOperation() == RWops::Operation::Write);
			EXPECT_EQUAL(rw.LastOperationProgress(), 3L);
			EXPECT_EQUAL(output.str(), std::string("abc"));

			rw.RecoverFromFailure();
			stream.clear();
			stream.exceptions(std::ios_base::goodbit);
			EXPECT_NO_EXCEPTION(rw.Close());
		}

		{
			std::stringstream input("abcdef");
			PartialReadFaultStreambuf fault_buffer(input.rdbuf(), 3);
			std::istream stream(&fault_buffer);
			stream.exceptions(std::ios_base::badbit);
			RWops rw((StreamRWops<std::istream>(stream)));

			char buffer[8] = {0};
			bool caught = false;
			try {
				rw.Read(buffer, 1, sizeof(buffer));
			} catch (TestRWopsError& e) {
				caught = true;
				EXPECT_EQUAL(std::string(e.what()), std::string("injected decryption failure"));
			}

			EXPECT_TRUE(caught);
			EXPECT_TRUE(rw.HasFailure());
			EXPECT_TRUE(rw.FailedOperation() == RWops::Operation::Read);
			EXPECT_EQUAL(rw.LastOperationProgress(), 3L);
			EXPECT_EQUAL(std::string(buffer, 3), std::string("abc"));
			EXPECT_EQUAL(fault_buffer.BytesRead(), 3L);

			rw.RecoverFromFailure();
			stream.clear();
			stream.exceptions(std::ios_base::goodbit);
			EXPECT_NO_EXCEPTION(rw.Close());
		}

		RWops rw = RWops::FromFile(TESTDATA_DIR "/test.txt");

		EXPECT_TRUE(rw.Tell() == 0);
		EXPECT_TRUE(rw.Size() == 9);
		char buf[8] = {0};
		EXPECT_TRUE(rw.Read(buf, 1, 8) == 8);
		EXPECT_TRUE(buf[0] == 'a');
		EXPECT_TRUE(buf[7] == 'h');
		EXPECT_TRUE(rw.Tell() == 8);
		EXPECT_TRUE(rw.Size() == 9);

		rw.Close();
	}

	// Fixed width reads/writes
	{
		std::vector<char> data, outdata;
		for (int i = 0; i < 28; i++)
			data.push_back(i);

		RWops rw((ContainerRWops<std::vector<char>>(data)));

		EXPECT_EQUAL(rw.ReadBE16(), 0x0001U);
		EXPECT_EQUAL(rw.ReadLE16(), 0x0302U);
		EXPECT_EQUAL(rw.ReadBE32(), 0x04050607U);
		EXPECT_EQUAL(rw.ReadLE32(), 0x0B0A0908U);
		EXPECT_EQUAL(rw.ReadBE64(), 0x0C0D0E0F10111213ULL);
		EXPECT_EQUAL(rw.ReadLE64(), 0x1B1A191817161514ULL);

		RWops rw1((ContainerRWops<std::vector<char>>(outdata)));

		EXPECT_EQUAL(rw1.WriteBE16(0x0001U), 1U);
		EXPECT_EQUAL(rw1.WriteLE16(0x0302U), 1U);
		EXPECT_EQUAL(rw1.WriteBE32(0x04050607U), 1U);
		EXPECT_EQUAL(rw1.WriteLE32(0x0B0A0908U), 1U);
		EXPECT_EQUAL(rw1.WriteBE64(0x0C0D0E0F10111213ULL), 1U);
		EXPECT_EQUAL(rw1.WriteLE64(0x1B1A191817161514ULL), 1U);

		EXPECT_EQUAL(data.size(), outdata.size());

		EXPECT_TRUE(data == outdata);
	}

HANDLE_EXCEPTION(Exception& e)
	std::cerr << "unexpected SDL exception was thrown during the test: " << e.what() << ": " << e.GetSDLError() << std::endl;
END_TEST()
