/*
  libSDL2pp - C++ bindings/wrapper for SDL2
  Copyright (C) 2014-2015 Dmitry Marakasov <amdmi3@amdmi3.ru>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/

#include <cassert>
#include <exception>

#include <SDL2pp/RWops.hh>
#include <SDL2pp/Exception.hh>

namespace SDL2pp {

Sint64 RWops::StdSizeFuncWrapper(SDL_RWops* context) {
	assert(context != nullptr);
	SDL_RWops* sdl_rwops = reinterpret_cast<SDL_RWops*>(context->hidden.unknown.data1);
	assert(sdl_rwops != nullptr);
	return sdl_rwops->size(sdl_rwops);
}

Sint64 RWops::StdSeekFuncWrapper(SDL_RWops* context, Sint64 offset, int whence) {
	assert(context != nullptr);
	SDL_RWops* sdl_rwops = reinterpret_cast<SDL_RWops*>(context->hidden.unknown.data1);
	assert(sdl_rwops != nullptr);
	return sdl_rwops->seek(sdl_rwops, offset, whence);
}

size_t RWops::StdReadFuncWrapper(SDL_RWops* context, void *ptr, size_t size, size_t maxnum) {
	assert(context != nullptr);
	SDL_RWops* sdl_rwops = reinterpret_cast<SDL_RWops*>(context->hidden.unknown.data1);
	assert(sdl_rwops != nullptr);
	return sdl_rwops->read(sdl_rwops, ptr, size, maxnum);
}

size_t RWops::StdWriteFuncWrapper(SDL_RWops* context, const void *ptr, size_t size, size_t num) {
	assert(context != nullptr);
	SDL_RWops* sdl_rwops = reinterpret_cast<SDL_RWops*>(context->hidden.unknown.data1);
	assert(sdl_rwops != nullptr);
	return sdl_rwops->write(sdl_rwops, ptr, size, num);
}

int RWops::StdCloseFuncWrapper(SDL_RWops* context) {
	assert(context != nullptr);
	SDL_RWops* sdl_rwops = reinterpret_cast<SDL_RWops*>(context->hidden.unknown.data1);
	RWops* rwops = reinterpret_cast<RWops*>(context->hidden.unknown.data2);
	assert(sdl_rwops != nullptr);
	assert(rwops != nullptr);

	// this automatically frees sdl_rwops
	int ret = sdl_rwops->close(sdl_rwops);

	SDL_FreeRW(rwops->rwops_);
	rwops->rwops_ = nullptr;
	rwops->is_closed_ = true;

	return ret;
}

Sint64 RWops::CustomSizeFuncWrapper(SDL_RWops* context) {
	assert(context != nullptr);
	CustomRWops* custom_rwops = reinterpret_cast<CustomRWops*>(context->hidden.unknown.data1);
	RWops* rwops = reinterpret_cast<RWops*>(context->hidden.unknown.data2);
	assert(custom_rwops != nullptr);
	assert(rwops != nullptr);

	if (rwops->is_closed_ || rwops->has_failure_) {
		SDL_SetError("RWops is in a failed state");
		return -1;
	}

	custom_rwops->ResetOperationProgress();

	try {
		Sint64 result = custom_rwops->Size();
		rwops->last_operation_progress_ = custom_rwops->GetOperationProgress();
		return result;
	} catch (...) {
		rwops->CaptureFailure(custom_rwops, Operation::Size);
		return -1;
	}
}

Sint64 RWops::CustomSeekFuncWrapper(SDL_RWops* context, Sint64 offset, int whence) {
	assert(context != nullptr);
	CustomRWops* custom_rwops = reinterpret_cast<CustomRWops*>(context->hidden.unknown.data1);
	RWops* rwops = reinterpret_cast<RWops*>(context->hidden.unknown.data2);
	assert(custom_rwops != nullptr);
	assert(rwops != nullptr);

	if (rwops->is_closed_ || rwops->has_failure_) {
		SDL_SetError("RWops is in a failed state");
		return -1;
	}

	custom_rwops->ResetOperationProgress();

	try {
		Sint64 result = custom_rwops->Seek(offset, whence);
		rwops->last_operation_progress_ = custom_rwops->GetOperationProgress();
		return result;
	} catch (...) {
		rwops->CaptureFailure(custom_rwops, Operation::Seek);
		return -1;
	}
}

size_t RWops::CustomReadFuncWrapper(SDL_RWops* context, void *ptr, size_t size, size_t maxnum) {
	assert(context != nullptr);
	CustomRWops* custom_rwops = reinterpret_cast<CustomRWops*>(context->hidden.unknown.data1);
	RWops* rwops = reinterpret_cast<RWops*>(context->hidden.unknown.data2);
	assert(custom_rwops != nullptr);
	assert(rwops != nullptr);

	if (rwops->is_closed_ || rwops->has_failure_) {
		SDL_SetError("RWops is in a failed state");
		return 0;
	}

	custom_rwops->ResetOperationProgress();

	try {
		size_t result = custom_rwops->Read(ptr, size, maxnum);
		Sint64 progress = custom_rwops->GetOperationProgress();
		if (progress == 0)
			progress = static_cast<Sint64>(result) * static_cast<Sint64>(size);
		rwops->last_operation_progress_ = progress;
		return result;
	} catch (...) {
		rwops->CaptureFailure(custom_rwops, Operation::Read);
		return 0;
	}
}

size_t RWops::CustomWriteFuncWrapper(SDL_RWops* context, const void *ptr, size_t size, size_t num) {
	assert(context != nullptr);
	CustomRWops* custom_rwops = reinterpret_cast<CustomRWops*>(context->hidden.unknown.data1);
	RWops* rwops = reinterpret_cast<RWops*>(context->hidden.unknown.data2);
	assert(custom_rwops != nullptr);
	assert(rwops != nullptr);

	if (rwops->is_closed_ || rwops->has_failure_) {
		SDL_SetError("RWops is in a failed state");
		return 0;
	}

	custom_rwops->ResetOperationProgress();

	try {
		size_t result = custom_rwops->Write(ptr, size, num);
		Sint64 progress = custom_rwops->GetOperationProgress();
		if (progress == 0)
			progress = static_cast<Sint64>(result) * static_cast<Sint64>(size);
		rwops->last_operation_progress_ = progress;
		return result;
	} catch (...) {
		rwops->CaptureFailure(custom_rwops, Operation::Write);
		return 0;
	}
}

int RWops::CustomCloseFuncWrapper(SDL_RWops* context) {
	assert(context != nullptr);
	CustomRWops* custom_rwops = reinterpret_cast<CustomRWops*>(context->hidden.unknown.data1);
	RWops* rwops = reinterpret_cast<RWops*>(context->hidden.unknown.data2);
	assert(custom_rwops != nullptr);
	assert(rwops != nullptr);

	custom_rwops->ResetOperationProgress();

	try {
		int ret = custom_rwops->Close();
		rwops->last_operation_progress_ = custom_rwops->GetOperationProgress();

		delete custom_rwops;

		SDL_FreeRW(rwops->rwops_);
		rwops->rwops_ = nullptr;
		rwops->is_closed_ = true;

		return ret;
	} catch (...) {
		rwops->CaptureFailure(custom_rwops, Operation::Close);

		delete custom_rwops;

		SDL_FreeRW(rwops->rwops_);
		rwops->rwops_ = nullptr;
		rwops->is_closed_ = true;

		return -1;
	}
}

void RWops::CaptureFailure(const CustomRWops* custom_rwops, Operation operation) noexcept {
	if (!has_failure_) {
		has_failure_ = true;
		failed_operation_ = operation;
		failure_ = std::current_exception();
		if (custom_rwops != nullptr)
			last_operation_progress_ = custom_rwops->GetOperationProgress();
		if (!failure_) {
			try {
				throw std::runtime_error("Unknown RWops operation failure");
			} catch (...) {
				failure_ = std::current_exception();
			}
		}
	}
}

void RWops::RethrowFailureIfPresent() const {
	if (has_failure_)
		std::rethrow_exception(failure_);
}

RWops RWops::CheckedCreateStandardRWops(SDL_RWops* sdl_rwops, const char* errmsg) {
	if (sdl_rwops == nullptr)
		throw Exception(errmsg);

	try {
		return RWops(sdl_rwops);
	} catch (...) {
		SDL_FreeRW(sdl_rwops);
		throw;
	}
}

RWops RWops::FromFP(FILE* file, bool autoclose) {
	return CheckedCreateStandardRWops(SDL_RWFromFP(file, autoclose ? SDL_TRUE : SDL_FALSE), "SDL_RWFromFP");
}

RWops RWops::FromConstMem(const void* mem, int size) {
	return CheckedCreateStandardRWops(SDL_RWFromConstMem(mem, size), "SDL_RWFromConstMem");
}

RWops RWops::FromMem(void* mem, int size) {
	return CheckedCreateStandardRWops(SDL_RWFromMem(mem, size), "SDL_RWFromMem");
}

RWops RWops::FromFile(const std::string& file, const std::string& mode) {
	return CheckedCreateStandardRWops(SDL_RWFromFile(file.c_str(), mode.c_str()), "SDL_RWFromFile");
}

RWops::RWops(SDL_RWops* rwops) {
	assert(rwops);

	rwops_ = SDL_AllocRW();
	if (rwops_ == nullptr)
		throw Exception("SDL_AllocRW");

	rwops_->size = StdSizeFuncWrapper;
	rwops_->seek = StdSeekFuncWrapper;
	rwops_->read = StdReadFuncWrapper;
	rwops_->write = StdWriteFuncWrapper;
	rwops_->close = StdCloseFuncWrapper;
	rwops_->type = 0x57525370; // "pSRW" for libSDLp[p] [S]tandard [RW]ops
	rwops_->hidden.unknown.data1 = static_cast<void*>(rwops);
	rwops_->hidden.unknown.data2 = static_cast<void*>(this);
}

RWops::RWops(RWops&& other) noexcept
	: rwops_(other.rwops_),
	  last_operation_progress_(other.last_operation_progress_),
	  has_failure_(other.has_failure_),
	  is_closed_(other.is_closed_),
	  failed_operation_(other.failed_operation_),
	  failure_(other.failure_) {
	other.rwops_ = nullptr;
	other.last_operation_progress_ = 0;
	other.has_failure_ = false;
	other.is_closed_ = false;
	other.failed_operation_ = Operation::Size;
	other.failure_ = nullptr;
	if (rwops_ != nullptr)
		rwops_->hidden.unknown.data2 = static_cast<void*>(this);
}

RWops& RWops::operator=(RWops&& other) noexcept {
	if (&other == this)
		return *this;
	if (rwops_ != nullptr)
		CloseInternal(false);
	rwops_ = other.rwops_;
	last_operation_progress_ = other.last_operation_progress_;
	has_failure_ = other.has_failure_;
	is_closed_ = other.is_closed_;
	failed_operation_ = other.failed_operation_;
	failure_ = other.failure_;
	other.rwops_ = nullptr;
	other.last_operation_progress_ = 0;
	other.has_failure_ = false;
	other.is_closed_ = false;
	other.failed_operation_ = Operation::Size;
	other.failure_ = nullptr;
	if (rwops_ != nullptr)
		rwops_->hidden.unknown.data2 = static_cast<void*>(this);
	return *this;
}

RWops::~RWops() noexcept {
	if (rwops_ != nullptr)
		CloseInternal(false);
}

SDL_RWops* RWops::Get() const {
	return rwops_;
}

int RWops::CloseInternal(bool rethrow_failure) {
	if (rwops_ == nullptr || is_closed_) {
		if (rethrow_failure && !is_closed_)
			RethrowFailureIfPresent();
		return 0;
	}

	int result = SDL_RWclose(rwops_);
	if (rethrow_failure)
		RethrowFailureIfPresent();
	return result;
}

int RWops::Close() {
	return CloseInternal(true);
}

bool RWops::HasFailure() const noexcept {
	return has_failure_;
}

Sint64 RWops::LastOperationProgress() const noexcept {
	return last_operation_progress_;
}

RWops::Operation RWops::FailedOperation() const noexcept {
	return failed_operation_;
}

void RWops::RethrowFailure() const {
	RethrowFailureIfPresent();
}

void RWops::RecoverFromFailure() noexcept {
	has_failure_ = false;
	failure_ = nullptr;
	last_operation_progress_ = 0;
	failed_operation_ = Operation::Size;
}

size_t RWops::Read(void* ptr, size_t size, size_t maxnum) {
	size_t result = SDL_RWread(rwops_, ptr, size, maxnum);
	RethrowFailureIfPresent();
	return result;
}

Sint64 RWops::Seek(Sint64 offset, int whence) {
	Sint64 result = SDL_RWseek(rwops_, offset, whence);
	RethrowFailureIfPresent();
	return result;
}

size_t RWops::Write(const void* ptr, size_t size, size_t num) {
	size_t result = SDL_RWwrite(rwops_, ptr, size, num);
	RethrowFailureIfPresent();
	return result;
}

Sint64 RWops::Tell() {
	return SDL_RWtell(rwops_);
}

Sint64 RWops::Size() {
	Sint64 result = SDL_RWsize(rwops_);
	RethrowFailureIfPresent();
	return result;
}

Uint16 RWops::ReadBE16() {
	return SDL_ReadBE16(rwops_);
}

Uint32 RWops::ReadBE32() {
	return SDL_ReadBE32(rwops_);
}

Uint64 RWops::ReadBE64() {
	return SDL_ReadBE64(rwops_);
}

Uint16 RWops::ReadLE16() {
	return SDL_ReadLE16(rwops_);
}

Uint32 RWops::ReadLE32() {
	return SDL_ReadLE32(rwops_);
}

Uint64 RWops::ReadLE64() {
	return SDL_ReadLE64(rwops_);
}

size_t RWops::WriteBE16(Uint16 value) {
	return SDL_WriteBE16(rwops_, value);
}

size_t RWops::WriteBE32(Uint32 value) {
	return SDL_WriteBE32(rwops_, value);
}

size_t RWops::WriteBE64(Uint64 value) {
	return SDL_WriteBE64(rwops_, value);
}

size_t RWops::WriteLE16(Uint16 value) {
	return SDL_WriteLE16(rwops_, value);
}

size_t RWops::WriteLE32(Uint32 value) {
	return SDL_WriteLE32(rwops_, value);
}

size_t RWops::WriteLE64(Uint64 value) {
	return SDL_WriteLE64(rwops_, value);
}

}
