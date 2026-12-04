#include <atomic>
#include <algorithm>
#include <thread>
#include <vector>

#include <SDL.h>
#include <SDL2pp/SDL2pp.hh>

#include "testing.h"
#include "movetest.hh"

using namespace SDL2pp;

BEGIN_TEST(int, char*[])
	SDL sdl(SDL_INIT_AUDIO);

	static constexpr int samplerate = 48000;

	AudioSpec spec(samplerate, AUDIO_S16SYS, 1, 4096);

	std::atomic_long callback_requests(0);

	{
		AudioDevice device(NullOpt, 0, spec, [&callback_requests](Uint8* stream, int len) {
					std::fill(stream, stream + len, 0);
					++callback_requests;
				});

		MOVE_TEST(AudioDevice, device, Get, 0)

		{
			// Default state
			EXPECT_EQUAL(device.GetStatus(), SDL_AUDIO_PAUSED);
			EXPECT_TRUE(callback_requests == 0);

			long saved_reqs = callback_requests;

			// Unpause
			device.Pause(false);
			EXPECT_EQUAL(device.GetStatus(), SDL_AUDIO_PLAYING);

			SDL_Delay(1000);
			EXPECT_TRUE(callback_requests > saved_reqs);

			// Pause
			device.Pause(true);
			EXPECT_EQUAL(device.GetStatus(), SDL_AUDIO_PAUSED);

			saved_reqs = callback_requests;

			SDL_Delay(1000);
			EXPECT_TRUE(callback_requests == saved_reqs);

			device.Pause(false);

			{
				// Lock
				AudioDevice::LockHandle lock = device.Lock();
				saved_reqs = callback_requests;

				SDL_Delay(1000);

				EXPECT_TRUE(callback_requests == saved_reqs);

				{
					// Recursive lock
					AudioDevice::LockHandle lock1(lock);

					AudioDevice::LockHandle lock2, lock4;

					lock2 = lock1;

					AudioDevice::LockHandle lock3(std::move(lock1));

					lock4 = std::move(lock2);

					SDL_Delay(1000);
				}

				EXPECT_TRUE(callback_requests == saved_reqs);
			}

			// Unlocked
			SDL_Delay(1000);
			EXPECT_TRUE(callback_requests > saved_reqs);

			// Change callback
			device.ChangeCallback([&callback_requests](Uint8* stream, int len) {
					std::fill(stream, stream + len, 0);
					--callback_requests;
				});

			saved_reqs = callback_requests;

			SDL_Delay(1000);
			EXPECT_TRUE(callback_requests < saved_reqs);

#if SDL_VERSION_ATLEAST(2, 0, 4)
			// Queue won't work for callbacked device
			EXPECT_EXCEPTION(device.QueueAudio(0, 0), Exception);
#endif
		}
	}

	{
		// Callback replacement takes effect at an audio-thread boundary
		struct CallbackState {
			std::atomic_bool callback_entered{false};
			std::atomic_bool release_callback{false};
			std::atomic_int old_calls{0};
			std::atomic_int new_calls{0};
			std::atomic_long old_position{0};
			std::atomic_long new_position{0};
		};

		CallbackState state;

		AudioDevice boundary_device(NullOpt, 0, spec, [&state](Uint8* stream, int len) {
				state.callback_entered = true;
				while (!state.release_callback)
					SDL_Delay(1);

				++state.old_calls;
				state.old_position += len;
				std::fill(stream, stream + len, 0);
			});

		boundary_device.Pause(false);

		while (!state.callback_entered)
			SDL_Delay(1);

		std::thread change_callback([&boundary_device, &state]() {
				boundary_device.ChangeCallback([&state](Uint8* stream, int len) {
						++state.new_calls;
						state.new_position += len;
						std::fill(stream, stream + len, 0);
					});
			});

		SDL_Delay(50);
		EXPECT_TRUE(state.old_calls == 0);
		EXPECT_TRUE(state.new_calls == 0);

		state.release_callback = true;
		change_callback.join();

		const int old_calls = state.old_calls;
		const long old_position = state.old_position;

		EXPECT_TRUE(old_calls == 1);
		EXPECT_TRUE(old_position > 0);

		SDL_Delay(200);

		EXPECT_TRUE(state.old_calls == old_calls);
		EXPECT_TRUE(state.old_position == old_position);
		EXPECT_TRUE(state.new_calls > 0);
		EXPECT_TRUE(state.new_position >= state.new_calls * spec.size);
	}

	{
		// A moved device keeps invoking the same callback through a stable state
		std::atomic_int callback_calls{0};
		std::atomic_long sample_position{0};

		AudioDevice source_device(NullOpt, 0, spec, [&callback_calls, &sample_position](Uint8* stream, int len) {
				++callback_calls;
				sample_position += len;
				std::fill(stream, stream + len, 0);
			});

		source_device.Pause(false);
		SDL_Delay(100);

		const int calls_before_move = callback_calls;
		const long position_before_move = sample_position;

		AudioDevice moved_device(std::move(source_device));

		EXPECT_TRUE(calls_before_move > 0);
		EXPECT_TRUE(position_before_move > 0);

		SDL_Delay(200);

		EXPECT_TRUE(callback_calls > calls_before_move);
		EXPECT_TRUE(sample_position > position_before_move);

		moved_device.Pause(true);
	}

	{
		// Closing waits for an in-flight callback before releasing its state
		struct CloseState {
			std::atomic_bool callback_entered{false};
			std::atomic_bool release_callback{false};
			std::atomic_bool callback_finished{false};
			std::atomic_int calls{0};
		};

		auto state = std::make_unique<CloseState>();
		CloseState* state_ptr = state.get();

		auto boundary_device = std::make_unique<AudioDevice>(NullOpt, 0, spec, [state_ptr](Uint8* stream, int len) {
				state_ptr->callback_entered = true;
				while (!state_ptr->release_callback)
					SDL_Delay(1);

				++state_ptr->calls;
				state_ptr->callback_finished = true;
				std::fill(stream, stream + len, 0);
			});

		boundary_device->Pause(false);

		while (!state_ptr->callback_entered)
			SDL_Delay(1);

		std::thread close_device([&boundary_device]() {
				boundary_device.reset();
			});

		SDL_Delay(50);
		EXPECT_TRUE(!state_ptr->callback_finished);

		state_ptr->release_callback = true;
		close_device.join();

		EXPECT_TRUE(state_ptr->callback_finished);
		EXPECT_TRUE(state_ptr->calls == 1);
	}

#if SDL_VERSION_ATLEAST(2, 0, 4)
	{
		AudioDevice device2 = AudioDevice(NullOpt, 0, spec);

		static constexpr Uint32 buflen = 8192;

		std::vector<unsigned char> queued_samples(buflen);
		for (Uint32 i = 0; i < buflen; ++i)
			queued_samples[i] = static_cast<unsigned char>(i & 0xff);

		device2.QueueAudio(queued_samples.data(), buflen);

		// Not sure if safe to check for equality; may it
		// already suck in some data?
		EXPECT_EQUAL(device2.GetQueuedAudioSize(), buflen);

		device2.Pause(false);

		for (int i = 0; i < 100 && device2.GetQueuedAudioSize() != 0; ++i)
			SDL_Delay(10);

		EXPECT_EQUAL(device2.GetQueuedAudioSize(), (Uint32)0);

		device2.ClearQueuedAudio();
		EXPECT_EQUAL(device2.GetQueuedAudioSize(), (Uint32)0);
	}

#if SDL_VERSION_ATLEAST(2, 0, 5)
	{
		// Captured samples are dequeued once and their positions advance by length
		AudioDevice capture_device(NullOpt, true, spec);

		capture_device.Pause(false);

		static constexpr Uint32 required_bytes = 8192;
		for (int i = 0; i < 100 && capture_device.GetQueuedAudioSize() < required_bytes; ++i)
			SDL_Delay(10);

		const Uint32 available = capture_device.GetQueuedAudioSize();
		EXPECT_TRUE(available >= required_bytes);

		std::vector<unsigned char> captured(4096);
		const Uint32 first = capture_device.DequeueAudio(captured.data(), captured.size());
		const Uint32 second = capture_device.DequeueAudio(captured.data(), captured.size());

		EXPECT_EQUAL(first, (Uint32)captured.size());
		EXPECT_EQUAL(second, (Uint32)captured.size());

		for (int i = 0; i < 100 && capture_device.GetQueuedAudioSize() > available - required_bytes; ++i)
			SDL_Delay(10);

		EXPECT_TRUE(capture_device.GetQueuedAudioSize() <= available - first - second);
		EXPECT_EQUAL(first + second, required_bytes);

		capture_device.Pause(true);
		capture_device.ClearQueuedAudio();
		EXPECT_EQUAL(capture_device.GetQueuedAudioSize(), (Uint32)0);
	}
#endif
#endif
END_TEST()
