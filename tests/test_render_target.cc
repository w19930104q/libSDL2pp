#include <vector>

#include <SDL.h>

#include <SDL2pp/SDL.hh>
#include <SDL2pp/Window.hh>
#include <SDL2pp/Renderer.hh>
#include <SDL2pp/Texture.hh>

#include "testing.h"

using namespace SDL2pp;

namespace {

class Pixels {
private:
	std::vector<unsigned char> data_;
	int width_;
	int height_;

public:
	Pixels(int width, int height) : data_(static_cast<size_t>(width) * height * 4), width_(width), height_(height) {
	}

	void Read(Renderer& renderer) {
		renderer.ReadPixels(Rect(0, 0, width_, height_), SDL_PIXELFORMAT_ARGB8888, data_.data(), width_ * 4);
	}

	bool IsColor(int x, int y, const Color& color) const {
		const size_t offset = (static_cast<size_t>(x) + static_cast<size_t>(y) * width_) * 4;
		return data_[offset] == color.b &&
		       data_[offset + 1] == color.g &&
		       data_[offset + 2] == color.r &&
		       data_[offset + 3] == color.a;
	}
};

bool SameState(const Renderer& renderer, const Rect& viewport, const Optional<Rect>& clip, const Point& logical, float scale_x, float scale_y) {
	float actual_scale_x = 0.0f;
	float actual_scale_y = 0.0f;
	renderer.GetScale(actual_scale_x, actual_scale_y);

	return renderer.GetViewport() == viewport &&
	       renderer.GetClipRect() == clip &&
	       renderer.GetLogicalSize() == logical &&
	       actual_scale_x == scale_x &&
	       actual_scale_y == scale_y &&
#if SDL_VERSION_ATLEAST(2, 0, 5)
	       renderer.GetIntegerScale() &&
#endif
	       true;
}

}

BEGIN_TEST(int, char*[])
	SDL sdl(SDL_INIT_VIDEO);
	Window window("render target state", 0, 0, 64, 64, 0);
	Renderer renderer(window, -1, SDL_RENDERER_TARGETTEXTURE);

	if (!renderer.TargetSupported()) {
		EXPECT_TRUE(false, "render target is not supported here, test was skipped", NON_FATAL);
		return 0;
	}

	Texture outer_texture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 32, 32);
	Texture inner_texture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 32, 32);
	inner_texture.SetBlendMode(SDL_BLENDMODE_NONE);
#if SDL_VERSION_ATLEAST(2, 0, 5)
	renderer.SetIntegerScale(true);
#endif

	const Color outer_color(10, 20, 30);
	const Color inner_color(40, 50, 60);
	const Color host_color(70, 80, 90);
	const Color clear_color(0, 0, 0, 255);
	const Color transfer_color(90, 100, 110);

	const Rect saved_viewport(1, 1, 30, 30);
	const Rect saved_clip(4, 5, 12, 10);
	const Point saved_logical(32, 32);
	constexpr float saved_scale = 2.0f;

	renderer.SetLogicalSize(saved_logical.x, saved_logical.y);
	renderer.SetViewport(saved_viewport);
	renderer.SetClipRect(saved_clip);

	Pixels host_pixels(64, 64);
	Pixels reference_pixels(64, 64);

	{
		auto outer = renderer.EnterTarget(outer_texture);

		renderer.SetClipRect(NullOpt);

		{
			auto inner = renderer.EnterTarget(inner_texture);

			// The outer target's clip must not leak into the inner one.
			renderer.SetDrawColor(inner_color);
			renderer.FillRect(0, 0, 15, 15);

			renderer.SetClipRect(Rect(8, 8, 8, 8));
			renderer.SetDrawColor(clear_color);
			renderer.FillRect(0, 0, 15, 15);
		}

		// Returning from the inner target restores the outer target
		// and its unclipped state.
		EXPECT_TRUE(!renderer.GetClipRect());
		renderer.Copy(inner_texture);

		{
			auto second_pass = renderer.EnterTarget(inner_texture);
			renderer.SetDrawColor(transfer_color);
			renderer.FillRect(16, 16, 24, 24);
		}

		EXPECT_TRUE(!renderer.GetClipRect());
		renderer.SetDrawColor(outer_color);
		renderer.FillRect(16, 16, 31, 31);
		renderer.Copy(inner_texture, Rect(16, 16, 9, 9), Rect(16, 16, 9, 9));

		Pixels target_pixels(32, 32);
		target_pixels.Read(renderer);

		// Fixed colors make these direct host/offscreen pixel comparisons.
		EXPECT_TRUE(target_pixels.IsColor(0, 0, inner_color));
		EXPECT_TRUE(target_pixels.IsColor(7, 7, inner_color));
		EXPECT_TRUE(target_pixels.IsColor(8, 8, clear_color));
		EXPECT_TRUE(target_pixels.IsColor(20, 20, transfer_color));
		EXPECT_TRUE(target_pixels.IsColor(26, 26, outer_color));
	}

	EXPECT_TRUE(SameState(renderer, saved_viewport, saved_clip, saved_logical, saved_scale, saved_scale));

	{
		auto restored = renderer.EnterTarget(outer_texture);
		restored.Restore();
		restored.Restore();
		EXPECT_TRUE(SameState(renderer, saved_viewport, saved_clip, saved_logical, saved_scale, saved_scale));
	}

	EXPECT_TRUE(SameState(renderer, saved_viewport, saved_clip, saved_logical, saved_scale, saved_scale));

	{
		Renderer::Target moved = renderer.EnterTarget(inner_texture);
		Renderer::Target target;
		target = std::move(moved);
	}

	EXPECT_TRUE(SameState(renderer, saved_viewport, saved_clip, saved_logical, saved_scale, saved_scale));

	renderer.SetDrawColor(clear_color);
	renderer.Clear();
	renderer.SetDrawColor(host_color);
	renderer.FillRect(0, 0, 15, 14);

	host_pixels.Read(renderer);

	// Logical size and the saved host clip still use the original
	// coordinate system after both target scopes have ended.
	EXPECT_TRUE(host_pixels.IsColor(30, 32, clear_color));
	EXPECT_TRUE(host_pixels.IsColor(16, 20, host_color));
	EXPECT_TRUE(host_pixels.IsColor(31, 29, host_color));
	EXPECT_TRUE(host_pixels.IsColor(30, 18, host_color));

	renderer.SetTarget();
	renderer.SetClipRect(NullOpt);
	renderer.SetViewport(NullOpt);
	renderer.SetScale(1.0f, 1.0f);
	renderer.SetLogicalSize(0, 0);

	renderer.SetDrawColor(clear_color);
	renderer.Clear();
	renderer.SetDrawColor(host_color);
	renderer.FillRect(0, 0, 31, 29);

	reference_pixels.Read(renderer);
	EXPECT_TRUE(reference_pixels.IsColor(16, 20, host_color));
	EXPECT_TRUE(reference_pixels.IsColor(31, 29, host_color));
	EXPECT_TRUE(reference_pixels.IsColor(32, 30, clear_color));
END_TEST()
