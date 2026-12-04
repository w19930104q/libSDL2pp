/*
  libSDL2pp - C++ bindings/wrapper for SDL2
  Copyright (C) 2013-2015 Dmitry Marakasov <amdmi3@amdmi3.ru>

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

#include <utility>
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include <SDL2pp/Config.hh>

#include <SDL_render.h>
#include <SDL_error.h>
#include <SDL_pixels.h>
#include <SDL_surface.h>
#ifdef SDL2PP_WITH_IMAGE
#	include <SDL_image.h>
#endif

#include <SDL2pp/Texture.hh>
#include <SDL2pp/Config.hh>
#include <SDL2pp/Renderer.hh>
#include <SDL2pp/Exception.hh>
#include <SDL2pp/Rect.hh>
#include <SDL2pp/Surface.hh>
#ifdef SDL2PP_WITH_IMAGE
#	include <SDL2pp/RWops.hh>
#endif

namespace SDL2pp {

namespace {

Rect ValidateTextureBlockRect(const Texture& texture, const Optional<Rect>& rect) {
	Rect block = rect ? *rect : Rect(0, 0, texture.GetWidth(), texture.GetHeight());

	if (block.x < 0 || block.y < 0 || block.w <= 0 || block.h <= 0) {
		SDL_InvalidParamError("rect");
		throw Exception("Texture::Update");
	}

	const int texture_width = texture.GetWidth();
	const int texture_height = texture.GetHeight();

	if (static_cast<int64_t>(block.x) + block.w > texture_width ||
	    static_cast<int64_t>(block.y) + block.h > texture_height) {
		SDL_SetError("Texture update rectangle (%d, %d, %d, %d) is outside texture (%d, %d)",
		             block.x, block.y, block.w, block.h, texture_width, texture_height);
		throw Exception("Texture::Update");
	}

	return block;
}

bool IsPackedYUVFormat(Uint32 format) {
	return format == SDL_PIXELFORMAT_YUY2 ||
	       format == SDL_PIXELFORMAT_UYVY ||
	       format == SDL_PIXELFORMAT_YVYU;
}

bool IsPlanarYUVFormat(Uint32 format) {
	return format == SDL_PIXELFORMAT_YV12 ||
	       format == SDL_PIXELFORMAT_IYUV ||
	       format == SDL_PIXELFORMAT_NV12 ||
	       format == SDL_PIXELFORMAT_NV21;
}

int ValidatePixelFormat(Uint32 format, const char* parameter_name, bool allow_planar_yuv) {
	if (format == SDL_PIXELFORMAT_UNKNOWN) {
		SDL_InvalidParamError(parameter_name);
		throw Exception("Texture::Update");
	}

	if (!allow_planar_yuv && IsPlanarYUVFormat(format)) {
		SDL_SetError("Planar YUV texture format %u requires SDL_UpdateYUVTexture/SDL_UpdateNVTexture",
		             static_cast<unsigned>(format));
		throw Exception("Texture::Update");
	}

	const int bytes_per_pixel = SDL_BYTESPERPIXEL(format);
	if (bytes_per_pixel <= 0 || bytes_per_pixel > 8) {
		SDL_InvalidParamError(parameter_name);
		throw Exception("Texture::Update");
	}

	return bytes_per_pixel;
}

int ValidateSourcePitch(int pitch, int width, int bytes_per_pixel) {
	if (pitch <= 0) {
		SDL_InvalidParamError("source_pitch");
		throw Exception("Texture::Update");
	}

	const uint64_t minimum_pitch = static_cast<uint64_t>(width) * static_cast<unsigned>(bytes_per_pixel);
	if (static_cast<uint64_t>(pitch) < minimum_pitch) {
		SDL_SetError("Source pitch %d is smaller than row size %llu for format with %d bytes per pixel",
		             pitch, static_cast<unsigned long long>(minimum_pitch), bytes_per_pixel);
		throw Exception("Texture::Update");
	}

	return pitch;
}

size_t CalculateBlockBufferSize(int width, int height, int bytes_per_pixel) {
	const uint64_t size = static_cast<uint64_t>(width) *
	                      static_cast<uint64_t>(height) *
	                      static_cast<unsigned>(bytes_per_pixel);

	if (size > std::numeric_limits<size_t>::max()) {
		SDL_OutOfMemory();
		throw Exception("Texture::Update");
	}

	return static_cast<size_t>(size);
}

} // namespace

Texture::Texture(SDL_Texture* texture) : texture_(texture) {
	assert(texture);
}

Texture::Texture(Renderer& renderer, Uint32 format, int access, int w, int h) {
	if ((texture_ = SDL_CreateTexture(renderer.Get(), format, access, w, h)) == nullptr)
		throw Exception("SDL_CreateTexture");
}

#ifdef SDL2PP_WITH_IMAGE
Texture::Texture(Renderer& renderer, RWops& rwops) {
	if ((texture_ = IMG_LoadTexture_RW(renderer.Get(), rwops.Get(), 0)) == nullptr)
		throw Exception("IMG_LoadTexture_RW");
}

Texture::Texture(Renderer& renderer, const std::string& path) {
	if ((texture_ = IMG_LoadTexture(renderer.Get(), path.c_str())) == nullptr)
		throw Exception("IMG_LoadTexture");
}
#endif

Texture::Texture(Renderer& renderer, const Surface& surface) {
	if ((texture_ = SDL_CreateTextureFromSurface(renderer.Get(), surface.Get())) == nullptr)
		throw Exception("SDL_CreateTextureFromSurface");
}

Texture::~Texture() {
	if (texture_ != nullptr)
		SDL_DestroyTexture(texture_);
}

Texture::Texture(Texture&& other) noexcept : texture_(other.texture_) {
	other.texture_ = nullptr;
}

Texture& Texture::operator=(Texture&& other) noexcept {
	if (&other == this)
		return *this;
	if (texture_ != nullptr)
		SDL_DestroyTexture(texture_);
	texture_ = other.texture_;
	other.texture_ = nullptr;
	return *this;
}

SDL_Texture* Texture::Get() const {
	return texture_;
}

Texture& Texture::Update(const Optional<Rect>& rect, const void* pixels, int pitch) {
	if (SDL_UpdateTexture(texture_, rect ? &*rect : nullptr, pixels, pitch) != 0)
		throw Exception("SDL_UpdateTexture");
	return *this;
}

Texture& Texture::Update(const Optional<Rect>& rect, Uint32 source_format, const void* pixels, int source_pitch) {
	if (pixels == nullptr) {
		SDL_InvalidParamError("pixels");
		throw Exception("Texture::Update");
	}

	const Rect block = ValidateTextureBlockRect(*this, rect);
	const Uint32 target_format = GetFormat();

	const int source_bytes_per_pixel = ValidatePixelFormat(source_format, "source_format", true);
	const int target_bytes_per_pixel = ValidatePixelFormat(target_format, "texture format", false);

	ValidateSourcePitch(source_pitch, block.w, source_bytes_per_pixel);

	if ((IsPackedYUVFormat(source_format) || IsPlanarYUVFormat(source_format)) && (block.w % 2 != 0)) {
		SDL_SetError("YUV source block width must be even for 4:2:2/4:2:0 formats");
		throw Exception("Texture::Update");
	}
	if ((IsPackedYUVFormat(target_format) || IsPlanarYUVFormat(target_format)) && (block.w % 2 != 0)) {
		SDL_SetError("YUV texture block width must be even");
		throw Exception("Texture::Update");
	}

	// The original path must remain byte-for-byte behavior when no conversion
	// is needed. This also preserves RGBA passthrough for matching formats.
	if (source_format == target_format)
		return Update(rect, pixels, source_pitch);

	const int target_row_bytes = block.w * target_bytes_per_pixel;
	const size_t staging_size = CalculateBlockBufferSize(block.w, block.h, target_bytes_per_pixel);
	std::vector<unsigned char> staging(staging_size);

	if (SDL_ConvertPixels(block.w, block.h, source_format, pixels, source_pitch,
	                      target_format, staging.data(), target_row_bytes) != 0)
		throw Exception("SDL_ConvertPixels");

	const int access = GetAccess();

	if (access == SDL_TEXTUREACCESS_STREAMING) {
		// Convert and validate before taking the lock. The staging buffer is
		// complete, so a failed conversion never reaches texture memory.
		Optional<Rect> lock_rect = block;
		LockHandle lock = Lock(lock_rect);

		const int target_pitch = lock.GetPitch();
		if (target_pitch <= 0 || target_pitch < target_row_bytes) {
			SDL_SetError("SDL_LockTexture returned invalid target pitch %d (row size %d)",
			             target_pitch, target_row_bytes);
			throw Exception("Texture::Update");
		}

		unsigned char* destination = static_cast<unsigned char*>(lock.GetPixels());
		for (int y = 0; y < block.h; ++y) {
			std::memcpy(destination + static_cast<size_t>(y) * static_cast<unsigned>(target_pitch),
			            staging.data() + static_cast<size_t>(y) * static_cast<unsigned>(target_row_bytes),
			            static_cast<size_t>(target_row_bytes));
		}

		// Explicit release makes the upload and lock-state recovery visible
		// before the method returns; the destructor is a no-op afterwards.
		lock.Unlock();
	} else {
		// Static and render-target textures keep using the established
		// SDL_UpdateTexture path. SDL applies the texture's internal pitch.
		Update(Optional<Rect>(block), staging.data(), target_row_bytes);
	}

	return *this;
}

Texture& Texture::UpdateBlock(const Optional<Rect>& rect, Uint32 source_format, const void* pixels, int source_pitch) {
	return Update(rect, source_format, pixels, source_pitch);
}

Texture& Texture::Update(const Optional<Rect>& rect, const void* pixels, int source_pitch, Uint32 source_format) {
	return Update(rect, source_format, pixels, source_pitch);
}

Texture& Texture::UpdateBlock(const Optional<Rect>& rect, const void* pixels, int source_pitch, Uint32 source_format) {
	return Update(rect, source_format, pixels, source_pitch);
}

Texture& Texture::Update(const Optional<Rect>& rect, Surface& surface) {
	Rect real_rect = rect ? *rect : Rect(0, 0, GetWidth(), GetHeight());

	real_rect.w = std::min(real_rect.w, surface.GetWidth());
	real_rect.h = std::min(real_rect.h, surface.GetHeight());

	if (GetFormat() == surface.GetFormat()) {
		Surface::LockHandle lock = surface.Lock();

		return Update(real_rect, lock.GetPixels(), lock.GetPitch());
	} else {
		Surface converted = surface.Convert(GetFormat());
		Surface::LockHandle lock = converted.Lock();

		return Update(real_rect, lock.GetPixels(), lock.GetPitch());
	}
}

Texture& Texture::Update(const Optional<Rect>& rect, Surface&& surface) {
	Rect real_rect = rect ? *rect : Rect(0, 0, GetWidth(), GetHeight());

	real_rect.w = std::min(real_rect.w, surface.GetWidth());
	real_rect.h = std::min(real_rect.h, surface.GetHeight());

	if (GetFormat() == surface.GetFormat()) {
		Surface::LockHandle lock = surface.Lock();

		return Update(real_rect, lock.GetPixels(), lock.GetPitch());
	} else {
		Surface converted = surface.Convert(GetFormat());
		Surface::LockHandle lock = converted.Lock();

		return Update(real_rect, lock.GetPixels(), lock.GetPitch());
	}
}

Texture& Texture::UpdateYUV(const Optional<Rect>& rect, const Uint8* yplane, int ypitch, const Uint8* uplane, int upitch, const Uint8* vplane, int vpitch) {
	if (SDL_UpdateYUVTexture(texture_, rect ? &*rect : nullptr, yplane, ypitch, uplane, upitch, vplane, vpitch) != 0)
		throw Exception("SDL_UpdateYUVTexture");
	return *this;
}

Texture& Texture::SetBlendMode(SDL_BlendMode blendMode) {
	if (SDL_SetTextureBlendMode(texture_, blendMode) != 0)
		throw Exception("SDL_SetTextureBlendMode");
	return *this;
}

Texture& Texture::SetAlphaMod(Uint8 alpha) {
	if (SDL_SetTextureAlphaMod(texture_, alpha) != 0)
		throw Exception("SDL_SetTextureAlphaMod");
	return *this;
}

Texture& Texture::SetColorMod(Uint8 r, Uint8 g, Uint8 b) {
	if (SDL_SetTextureColorMod(texture_, r, g, b) != 0)
		throw Exception("SDL_SetTextureColorMod");
	return *this;
}

Texture& Texture::SetColorAndAlphaMod(const Color& color) {
	return SetColorMod(color.r, color.g, color.b).SetAlphaMod(color.a);
}

Texture::LockHandle Texture::Lock(const Optional<Rect>& rect) {
	return LockHandle(this, rect);
}

Uint32 Texture::GetFormat() const {
	Uint32 format;
	if (SDL_QueryTexture(texture_, &format, nullptr, nullptr, nullptr) != 0)
		throw Exception("SDL_QueryTexture");
	return format;
}

int Texture::GetAccess() const {
	int access;
	if (SDL_QueryTexture(texture_, nullptr, &access, nullptr, nullptr) != 0)
		throw Exception("SDL_QueryTexture");
	return access;
}

int Texture::GetWidth() const {
	int w;
	if (SDL_QueryTexture(texture_, nullptr, nullptr, &w, nullptr) != 0)
		throw Exception("SDL_QueryTexture");
	return w;
}

int Texture::GetHeight() const {
	int h;
	if (SDL_QueryTexture(texture_, nullptr, nullptr, nullptr, &h) != 0)
		throw Exception("SDL_QueryTexture");
	return h;
}

Point Texture::GetSize() const {
	int w, h;
	if (SDL_QueryTexture(texture_, nullptr, nullptr, &w, &h) != 0)
		throw Exception("SDL_QueryTexture");
	return Point(w, h);
}

Uint8 Texture::GetAlphaMod() const {
	Uint8 alpha;
	if (SDL_GetTextureAlphaMod(texture_, &alpha) != 0)
		throw Exception("SDL_GetTextureAlphaMod");
	return alpha;
}

SDL_BlendMode Texture::GetBlendMode() const {
	SDL_BlendMode mode;
	if (SDL_GetTextureBlendMode(texture_, &mode) != 0)
		throw Exception("SDL_GetTextureBlendMode");
	return mode;
}

void Texture::GetColorMod(Uint8& r, Uint8& g, Uint8& b) const {
	if (SDL_GetTextureColorMod(texture_, &r, &g, &b) != 0)
		throw Exception("SDL_GetTextureColorMod");
}

Color Texture::GetColorAndAlphaMod() const {
	Color color;
	GetColorMod(color.r, color.g, color.b);
	color.a = GetAlphaMod();
	return color;
}

}
