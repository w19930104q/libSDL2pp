#include <SDL.h>

#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include <SDL2pp/Renderer.hh>
#include <SDL2pp/Exception.hh>
#include <SDL2pp/SDL.hh>
#include <SDL2pp/Texture.hh>
#include <SDL2pp/Window.hh>

#include "testing.h"

using namespace SDL2pp;

namespace {

struct SourceCase {
	std::string name;
	Uint32 format;
	Rect rect;
	Color expected;
	int tolerance;
	int pitch;
	std::vector<Uint8> pixels;
};

struct LockFailure : std::exception {
};

SourceCase MakeSourceCase(std::string name, Uint32 format, const Rect& rect, const Color& color,
                          int row_padding = 0, int tolerance = 0) {
	const int bytes_per_pixel = SDL_BYTESPERPIXEL(format);
	const int row_bytes = rect.w * bytes_per_pixel;
	const int pitch = row_bytes + row_padding;

	SourceCase test_case;
	test_case.name = std::move(name);
	test_case.format = format;
	test_case.rect = rect;
	test_case.expected = color;
	test_case.tolerance = tolerance;
	test_case.pitch = pitch;
	test_case.pixels.assign(static_cast<size_t>(rect.h) * static_cast<size_t>(pitch), 0x5A);

	SDL_PixelFormat* format_info = SDL_AllocFormat(format);
	Uint32 mapped = SDL_MapRGBA(format_info, color.r, color.g, color.b, color.a);
	SDL_FreeFormat(format_info);

	for (int y = 0; y < rect.h; ++y) {
		for (int x = 0; x < rect.w; ++x) {
			Uint8* destination = test_case.pixels.data() +
			                     static_cast<size_t>(y) * pitch +
			                     static_cast<size_t>(x) * bytes_per_pixel;
			std::memcpy(destination, &mapped, static_cast<size_t>(bytes_per_pixel));
		}
	}

	return test_case;
}

std::vector<Uint8> MakeRgb24Background(int width, int height, const Color& color) {
	std::vector<Uint8> pixels(static_cast<size_t>(width) * height * 3);
	for (int y = 0; y < height; ++y) {
		for (int x = 0; x < width; ++x) {
			size_t offset = (static_cast<size_t>(y) * width + x) * 3;
			pixels[offset + 0] = color.r;
			pixels[offset + 1] = color.g;
			pixels[offset + 2] = color.b;
		}
	}
	return pixels;
}

class TextureReader {
private:
	Renderer& renderer_;
	int width_;
	int height_;
	Texture readback_;

public:
	TextureReader(Renderer& renderer, int width, int height)
		: renderer_(renderer),
		  width_(width),
		  height_(height),
		  readback_(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, width, height) {
		readback_.SetBlendMode(SDL_BLENDMODE_NONE);
	}

	std::vector<Uint8> Read(Texture& texture) {
		texture.SetBlendMode(SDL_BLENDMODE_NONE);
		renderer_.SetTarget(readback_);
		renderer_.SetDrawColor(0, 0, 0, 255);
		renderer_.Clear();
		renderer_.Copy(texture);

		std::vector<Uint8> pixels(static_cast<size_t>(width_) * height_ * 4);
		renderer_.ReadPixels(NullOpt, SDL_PIXELFORMAT_ARGB8888, pixels.data(), width_ * 4);
		renderer_.SetTarget();
		return pixels;
	}

	static Color At(const std::vector<Uint8>& pixels, int width, int x, int y) {
		const size_t offset = (static_cast<size_t>(y) * width + x) * 4;
		// SDL_PIXELFORMAT_ARGB8888 is stored as B, G, R, A on this platform.
		return Color(pixels[offset + 2], pixels[offset + 1], pixels[offset + 0], pixels[offset + 3]);
	}

	int GetWidth() const {
		return width_;
	}
};

int ColorDifference(Uint8 actual, Uint8 expected) {
	return std::abs(static_cast<int>(actual) - static_cast<int>(expected));
}

bool IsPackedYuvFormat(Uint32 format) {
	return format == SDL_PIXELFORMAT_YUY2 ||
	       format == SDL_PIXELFORMAT_UYVY ||
	       format == SDL_PIXELFORMAT_YVYU;
}

bool BlockMatches(const std::vector<Uint8>& pixels, int texture_width, const SourceCase& test_case,
                  std::string* mismatch = nullptr) {
	for (int y = test_case.rect.y; y < test_case.rect.y + test_case.rect.h; ++y) {
		for (int x = test_case.rect.x; x < test_case.rect.x + test_case.rect.w; ++x) {
			Color actual = TextureReader::At(pixels, texture_width, x, y);
			if (ColorDifference(actual.r, test_case.expected.r) > test_case.tolerance ||
			    ColorDifference(actual.g, test_case.expected.g) > test_case.tolerance ||
			    ColorDifference(actual.b, test_case.expected.b) > test_case.tolerance ||
			    actual.a != test_case.expected.a) {
				if (mismatch != nullptr) {
					*mismatch = "pixel (" + std::to_string(x) + ", " + std::to_string(y) +
					            ") is RGBA(" + std::to_string(actual.r) + ", " +
					            std::to_string(actual.g) + ", " + std::to_string(actual.b) + ", " +
					            std::to_string(actual.a) + "), expected RGBA(" +
					            std::to_string(test_case.expected.r) + ", " +
					            std::to_string(test_case.expected.g) + ", " +
					            std::to_string(test_case.expected.b) + ", " +
					            std::to_string(test_case.expected.a) + ")";
				}
				return false;
			}
		}
	}
	return true;
}

void WriteRgb24Pixel(Texture::LockHandle& lock, int x, int y, const Color& color) {
	Uint8* pixels = static_cast<Uint8*>(lock.GetPixels());
	const int pitch = lock.GetPitch();
	Uint8* pixel = pixels + static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 3;
	pixel[0] = color.r;
	pixel[1] = color.g;
	pixel[2] = color.b;
}

} // namespace

BEGIN_TEST(int, char*[])
	if (std::getenv("DISPLAY") == nullptr && std::getenv("WAYLAND_DISPLAY") == nullptr)
		SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);

	SDL sdl(SDL_INIT_VIDEO);
	Window window("texture pixel format updates", 0, 0, 128, 64, SDL_WINDOW_HIDDEN);
	Renderer renderer(window, -1, SDL_RENDERER_SOFTWARE | SDL_RENDERER_TARGETTEXTURE);

	SDL_RendererInfo renderer_info{};
	renderer.GetInfo(renderer_info);
	EXPECT_TRUE((renderer_info.flags & SDL_RENDERER_TARGETTEXTURE) != 0,
	            "software renderer supports offscreen pixel readback", NON_FATAL);

	constexpr int width = 16;
	constexpr int height = 8;
	const Color background(7, 9, 11, 255);
	const std::vector<Uint8> background_pixels = MakeRgb24Background(width, height, background);

	std::vector<SourceCase> cases;
	cases.push_back(MakeSourceCase("RGB24", SDL_PIXELFORMAT_RGB24, Rect(0, 0, 4, 2), Color(220, 32, 48), 4));
	cases.push_back(MakeSourceCase("BGR24", SDL_PIXELFORMAT_BGR24, Rect(4, 0, 4, 2), Color(32, 190, 214), 2));
	cases.push_back(MakeSourceCase("RGB565 red", SDL_PIXELFORMAT_RGB565, Rect(8, 0, 2, 2), Color(255, 0, 0), 2));
	cases.push_back(MakeSourceCase("BGR565 blue", SDL_PIXELFORMAT_BGR565, Rect(10, 0, 2, 2), Color(0, 0, 255), 2));
	cases.push_back(MakeSourceCase("ARGB8888", SDL_PIXELFORMAT_ARGB8888, Rect(12, 0, 2, 2), Color(18, 124, 222)));
	cases.push_back(MakeSourceCase("RGBA8888", SDL_PIXELFORMAT_RGBA8888, Rect(14, 0, 2, 2), Color(214, 122, 28)));
	cases.push_back(MakeSourceCase("BGRA8888", SDL_PIXELFORMAT_BGRA8888, Rect(0, 2, 4, 2), Color(12, 204, 92), 4));
	cases.push_back(MakeSourceCase("ABGR8888", SDL_PIXELFORMAT_ABGR8888, Rect(4, 2, 4, 2), Color(92, 104, 208)));
	cases.push_back(MakeSourceCase("RGBX8888", SDL_PIXELFORMAT_RGBX8888, Rect(8, 2, 4, 2), Color(12, 34, 56)));
	cases.push_back(MakeSourceCase("BGRX8888", SDL_PIXELFORMAT_BGRX8888, Rect(12, 2, 4, 2), Color(65, 130, 200)));
	cases.push_back(MakeSourceCase("padded RGB24 block", SDL_PIXELFORMAT_RGB24, Rect(0, 4, 5, 2), Color(100, 150, 200), 5));
	cases.push_back(MakeSourceCase("padded BGR24 block", SDL_PIXELFORMAT_BGR24, Rect(5, 4, 5, 2), Color(200, 150, 100), 7));

	TextureReader reader(renderer, width, height);

	// Streaming RGB target: all blocks share one texture and use the lock-pitch path.
	Texture streaming_texture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, width, height);
	streaming_texture.Update(NullOpt, background_pixels.data(), width * 3);

	for (const SourceCase& test_case : cases) {
		EXPECT_NO_EXCEPTION(
			streaming_texture.Update(test_case.rect, test_case.format, test_case.pixels.data(), test_case.pitch),
			test_case.name);
	}

	std::vector<Uint8> streaming_pixels = reader.Read(streaming_texture);
	for (const SourceCase& test_case : cases) {
		std::string mismatch;
		EXPECT_TRUE(BlockMatches(streaming_pixels, width, test_case, &mismatch),
		            test_case.name + " " + mismatch);
	}

	EXPECT_TRUE(TextureReader::At(streaming_pixels, width, 10, 5).r == background.r &&
	            TextureReader::At(streaming_pixels, width, 10, 5).g == background.g &&
	            TextureReader::At(streaming_pixels, width, 10, 5).b == background.b,
	            "source-padded blocks do not overwrite adjacent background");
	EXPECT_TRUE(TextureReader::At(streaming_pixels, width, 15, 4).b == background.b &&
	            TextureReader::At(streaming_pixels, width, 0, 7).r == background.r,
	            "partial updates preserve untouched rows and columns");

	// Odd-width RGB24 textures have padded target lock pitch (for example 15
	// bytes of pixels in a 16-byte row). The writer must stride by lock pitch.
	{
		constexpr int odd_width = 5;
		constexpr int odd_height = 2;
		Texture odd_pitch_texture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING,
		                           odd_width, odd_height);
		std::vector<Uint8> odd_background =
			MakeRgb24Background(odd_width, odd_height, Color(10, 20, 30));
		odd_pitch_texture.Update(NullOpt, odd_background.data(), odd_width * 3);

		SourceCase odd_case = MakeSourceCase("odd target pitch BGR24", SDL_PIXELFORMAT_BGR24,
		                                     Rect(0, 0, odd_width, odd_height), Color(210, 120, 30), 7);
		EXPECT_NO_EXCEPTION(odd_pitch_texture.UpdateBlock(odd_case.rect, odd_case.format,
		                                                  odd_case.pixels.data(), odd_case.pitch),
		                    "odd-width block with padded source and target pitches");
		EXPECT_NO_EXCEPTION(odd_pitch_texture.Update(odd_case.rect, odd_case.pixels.data(),
		                                             odd_case.pitch, odd_case.format),
		                    "format-last Update argument order");

		TextureReader odd_reader(renderer, odd_width, odd_height);
		std::vector<Uint8> odd_pixels = odd_reader.Read(odd_pitch_texture);
		std::string odd_mismatch;
		EXPECT_TRUE(BlockMatches(odd_pixels, odd_width, odd_case, &odd_mismatch),
		            "odd target pitch pixels " + odd_mismatch);
	}

	// Static RGB target keeps using SDL_UpdateTexture and the format-aware staging path.
	Texture static_texture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, width, height);
	static_texture.Update(NullOpt, background_pixels.data(), width * 3);

	for (const SourceCase& test_case : cases) {
		EXPECT_NO_EXCEPTION(
			static_texture.UpdateBlock(test_case.rect, test_case.format, test_case.pixels.data(), test_case.pitch),
			test_case.name + " on static texture");
	}

	std::vector<Uint8> static_pixels = reader.Read(static_texture);
	for (const SourceCase& test_case : cases) {
		std::string mismatch;
		EXPECT_TRUE(BlockMatches(static_pixels, width, test_case, &mismatch),
		            "static " + test_case.name + " " + mismatch);
	}

	// The original raw static Update() result is still byte-oriented RGB24.
	std::vector<Uint8> raw_red(static_cast<size_t>(4) * 2 * 3, 0);
	for (int y = 0; y < 2; ++y) {
		for (int x = 0; x < 4; ++x) {
			size_t offset = (static_cast<size_t>(y) * 4 + x) * 3;
			raw_red[offset + 0] = 255;
			raw_red[offset + 1] = 0;
			raw_red[offset + 2] = 0;
		}
	}
	static_texture.Update(Rect(0, 6, 4, 2), raw_red.data(), 4 * 3);
	std::vector<Uint8> static_after_raw = reader.Read(static_texture);
	EXPECT_TRUE(TextureReader::At(static_after_raw, width, 0, 6).r == 255 &&
	            TextureReader::At(static_after_raw, width, 3, 7).b == 0,
	            "original raw RGB24 static update still works");
	EXPECT_TRUE(TextureReader::At(static_after_raw, width, 4, 6).r == background.r,
	            "raw block respects its rectangle");

	// Matching RGBA source and target takes the direct passthrough path.
	constexpr int rgba_width = 8;
	constexpr int rgba_height = 4;
	Texture rgba_texture(renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING,
	                     rgba_width, rgba_height);
	SourceCase rgba_background = MakeSourceCase("RGBA background", SDL_PIXELFORMAT_RGBA8888,
	                                            Rect(0, 0, rgba_width, rgba_height), Color(10, 20, 30));
	rgba_texture.Update(NullOpt, rgba_background.pixels.data(), rgba_background.pitch);

	SourceCase rgba_block = MakeSourceCase("RGBA passthrough block", SDL_PIXELFORMAT_RGBA8888,
	                                       Rect(1, 1, 3, 2), Color(200, 100, 50), 4);
	EXPECT_NO_EXCEPTION(rgba_texture.UpdateBlock(rgba_block.rect, rgba_block.format,
	                                             rgba_block.pixels.data(), rgba_block.pitch),
	                    "matching RGBA format passes through");

	TextureReader rgba_reader(renderer, rgba_width, rgba_height);
	std::vector<Uint8> rgba_pixels = rgba_reader.Read(rgba_texture);
	std::string rgba_mismatch;
	EXPECT_TRUE(BlockMatches(rgba_pixels, rgba_width, rgba_block, &rgba_mismatch),
	            "RGBA passthrough pixels " + rgba_mismatch);
	Color rgba_outside = TextureReader::At(rgba_pixels, rgba_width, 0, 0);
	EXPECT_TRUE(rgba_outside.r == 10 && rgba_outside.g == 20 && rgba_outside.b == 30,
	            "RGBA block does not change background");

	// Packed and planar YUV source blocks are converted to the RGB target.
	{
		constexpr int yuv_width = 4;
		constexpr int yuv_height = 2;
		std::vector<Uint8> red_rgb(static_cast<size_t>(yuv_width) * yuv_height * 3);
		for (int y = 0; y < yuv_height; ++y) {
			for (int x = 0; x < yuv_width; ++x) {
				size_t offset = (static_cast<size_t>(y) * yuv_width + x) * 3;
				red_rgb[offset + 0] = 255;
				red_rgb[offset + 1] = 0;
				red_rgb[offset + 2] = 0;
			}
		}

		Texture yuv_texture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING,
		                    yuv_width, yuv_height);
		TextureReader yuv_reader(renderer, yuv_width, yuv_height);
		const Uint32 yuv_formats[] = {
			SDL_PIXELFORMAT_YUY2, SDL_PIXELFORMAT_UYVY, SDL_PIXELFORMAT_YVYU,
			SDL_PIXELFORMAT_YV12, SDL_PIXELFORMAT_IYUV,
			SDL_PIXELFORMAT_NV12, SDL_PIXELFORMAT_NV21
		};

		for (Uint32 yuv_format : yuv_formats) {
			const bool packed_yuv = IsPackedYuvFormat(yuv_format);
			const int yuv_pitch = packed_yuv ? yuv_width * 2 + 4 : yuv_width;
			const size_t yuv_size = packed_yuv
				? static_cast<size_t>(yuv_height) * yuv_pitch
				: static_cast<size_t>(yuv_width) * yuv_height * 3 / 2;
			std::vector<Uint8> yuv_source(yuv_size, 0x5A);

			int convert_rc = SDL_ConvertPixels(yuv_width, yuv_height, SDL_PIXELFORMAT_RGB24,
			                                   red_rgb.data(), yuv_width * 3, yuv_format,
			                                   yuv_source.data(), yuv_pitch);
			EXPECT_EQUAL(convert_rc, 0, SDL_GetPixelFormatName(yuv_format));
			EXPECT_NO_EXCEPTION(yuv_texture.UpdateBlock(Rect(0, 0, yuv_width, yuv_height),
			                                            yuv_format, yuv_source.data(), yuv_pitch),
			                    SDL_GetPixelFormatName(yuv_format));

			std::vector<Uint8> yuv_pixels = yuv_reader.Read(yuv_texture);
			bool red_after_yuv = true;
			std::string yuv_detail;
			for (int y = 0; y < yuv_height; ++y) {
				for (int x = 0; x < yuv_width; ++x) {
					Color actual = TextureReader::At(yuv_pixels, yuv_width, x, y);
					if (actual.r < 240 || actual.g > 12 || actual.b > 12) {
						red_after_yuv = false;
						yuv_detail = "pixel (" + std::to_string(x) + ", " + std::to_string(y) +
						             ") is RGB(" + std::to_string(actual.r) + ", " +
						             std::to_string(actual.g) + ", " + std::to_string(actual.b) + ")";
					}
				}
			}
			EXPECT_TRUE(red_after_yuv,
			            std::string(SDL_GetPixelFormatName(yuv_format)) + " converts red YUV to RGB " + yuv_detail);
		}

		Texture planar_target(renderer, SDL_PIXELFORMAT_YV12, SDL_TEXTUREACCESS_STREAMING,
		                      yuv_width, yuv_height);
		EXPECT_EXCEPTION(planar_target.UpdateBlock(Rect(0, 0, yuv_width, yuv_height),
		                                          SDL_PIXELFORMAT_RGB24, red_rgb.data(), yuv_width * 3),
		                 SDL2pp::Exception, "planar YUV target uses dedicated UpdateYUV API");
	}

	// A failed block must leave the previous texture version intact and must
	// not leave a lock or corrupt the next successful frame.
	constexpr int failure_width = 8;
	constexpr int failure_height = 4;
	Texture failure_texture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING,
	                         failure_width, failure_height);
	std::vector<Uint8> failure_background =
		MakeRgb24Background(failure_width, failure_height, Color(11, 22, 33));
	failure_texture.Update(NullOpt, failure_background.data(), failure_width * 3);

	SourceCase green_block = MakeSourceCase("previous green block", SDL_PIXELFORMAT_BGR24,
	                                        Rect(1, 1, 2, 2), Color(0, 255, 0), 2);
	failure_texture.UpdateBlock(green_block.rect, green_block.format,
	                             green_block.pixels.data(), green_block.pitch);

	TextureReader failure_reader(renderer, failure_width, failure_height);
	std::vector<Uint8> good_snapshot = failure_reader.Read(failure_texture);
	EXPECT_TRUE(TextureReader::At(good_snapshot, failure_width, 2, 2).g == 255,
	            "failed-update test starts with a known previous frame");

	std::vector<Uint8> dummy_source(64, 0);
	EXPECT_EXCEPTION(failure_texture.UpdateBlock(Rect(0, 0, failure_width, failure_height),
	                                            SDL_PIXELFORMAT_RGB24, nullptr, failure_width * 3),
	                 SDL2pp::Exception, "null source is rejected");
	EXPECT_EXCEPTION(failure_texture.UpdateBlock(Rect(-1, 0, 2, 2), SDL_PIXELFORMAT_RGB24,
	                                            dummy_source.data(), 6),
	                 SDL2pp::Exception, "negative rectangle is rejected");
	EXPECT_EXCEPTION(failure_texture.UpdateBlock(Rect(failure_width, 0, 1, 1),
	                                            SDL_PIXELFORMAT_RGB24, dummy_source.data(), 3),
	                 SDL2pp::Exception, "right-outside rectangle is rejected");
	EXPECT_EXCEPTION(failure_texture.UpdateBlock(Rect(0, failure_height, 1, 1),
	                                            SDL_PIXELFORMAT_RGB24, dummy_source.data(), 3),
	                 SDL2pp::Exception, "bottom-outside rectangle is rejected");
	EXPECT_EXCEPTION(failure_texture.UpdateBlock(Rect(0, 0, 0, 2), SDL_PIXELFORMAT_RGB24,
	                                            dummy_source.data(), 6),
	                 SDL2pp::Exception, "empty rectangle is rejected");
	EXPECT_EXCEPTION(failure_texture.UpdateBlock(Rect(0, 0, 2, 2), SDL_PIXELFORMAT_RGB24,
	                                            dummy_source.data(), 1),
	                 SDL2pp::Exception, "too-small source pitch is rejected");
	EXPECT_EXCEPTION(failure_texture.UpdateBlock(Rect(0, 0, 2, 2), SDL_PIXELFORMAT_UNKNOWN,
	                                            dummy_source.data(), 6),
	                 SDL2pp::Exception, "unknown source format is rejected");

	std::vector<Uint8> after_failures = failure_reader.Read(failure_texture);
	EXPECT_TRUE(after_failures == good_snapshot, "all failed blocks preserve the previous texture pixels");

	// LockHandle explicit release and move ownership both restore lock state.
	{
		Texture::LockHandle lock = failure_texture.Lock(Rect(0, 0, 1, 1));
		EXPECT_TRUE(lock.IsLocked(), "new lock reports locked");
		WriteRgb24Pixel(lock, 0, 0, Color(11, 22, 33));
		lock.Unlock();
		EXPECT_TRUE(!lock.IsLocked(), "explicit Unlock clears lock state");
		lock.Unlock();
	}

	{
		Texture::LockHandle first = failure_texture.Lock(Rect(0, 0, 1, 1));
		WriteRgb24Pixel(first, 0, 0, Color(11, 22, 33));
		Texture::LockHandle second;
		second = std::move(first);
		EXPECT_TRUE(second.IsLocked(), "moved lock remains owned by destination");
		EXPECT_TRUE(!first.IsLocked(), "moved-from lock is empty");
		second.Unlock();
		EXPECT_TRUE(!second.IsLocked(), "moved lock can be released explicitly");
	}

	auto failing_locked_block = [&]() {
		Texture::LockHandle lock = failure_texture.Lock(Rect(0, 0, 1, 1));
		WriteRgb24Pixel(lock, 0, 0, Color(11, 22, 33));
		throw LockFailure();
	};
	EXPECT_EXCEPTION(failing_locked_block(), LockFailure,
	                 "exception during a locked block unwinds the lock handle");

	{
		Texture::LockHandle recovery_lock = failure_texture.Lock(Rect(0, 0, 1, 1));
		EXPECT_TRUE(recovery_lock.IsLocked(), "texture can be locked again after failed block");
		WriteRgb24Pixel(recovery_lock, 0, 0, Color(11, 22, 33));
	}

	// The next frame's valid block must update normally instead of turning black.
	SourceCase red_recovery = MakeSourceCase("red recovery block", SDL_PIXELFORMAT_BGR24,
	                                         Rect(5, 2, 2, 2), Color(255, 0, 0));
	EXPECT_NO_EXCEPTION(failure_texture.Update(red_recovery.rect, red_recovery.format,
	                                           red_recovery.pixels.data(), red_recovery.pitch),
	                    "valid block after failures succeeds");

	std::vector<Uint8> recovered_pixels = failure_reader.Read(failure_texture);
	Color recovered_red = TextureReader::At(recovered_pixels, failure_width, 5, 2);
	Color recovered_green = TextureReader::At(recovered_pixels, failure_width, 2, 2);
	Color recovered_background = TextureReader::At(recovered_pixels, failure_width, 0, 0);
	EXPECT_TRUE(recovered_red.r == 255 && recovered_red.g == 0 && recovered_red.b == 0,
	            "next frame contains the new recovery block with correct R/B order");
	EXPECT_TRUE(recovered_green.g == 255 && recovered_green.r == 0 && recovered_green.b == 0,
	            "previous successful block remains visible");
	EXPECT_TRUE(recovered_background.r == 11 && recovered_background.g == 22 && recovered_background.b == 33,
	            "background remains present after lock recovery");
END_TEST()
