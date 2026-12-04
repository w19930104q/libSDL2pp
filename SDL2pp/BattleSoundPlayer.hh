/*
  libSDL2pp - C++ bindings/wrapper for SDL2
  Copyright (C) 2026 Dmitry Marakasov <amdmi3@amdmi3.ru>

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

#ifndef SDL2PP_BATTLE_SOUND_PLAYER_HH
#define SDL2PP_BATTLE_SOUND_PLAYER_HH

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace SDL2pp {

////////////////////////////////////////////////////////////
/// \brief Reference-counted audio resource used by BattleSoundPlayer
///
/// The object models the ownership boundary around a native audio handle
/// such as Mix_Chunk. Each active playback adds one reference and the
/// single terminal transition releases that playback reference exactly
/// once. The owner of the initial reference keeps the resource alive
/// until all playbacks have finished.
///
////////////////////////////////////////////////////////////
class BattleSound {
public:
	explicit BattleSound(std::string id = std::string()) : id_(std::move(id)), refs_(1) {
	}

	virtual ~BattleSound() = default;

	BattleSound(const BattleSound&) = delete;
	BattleSound& operator=(const BattleSound&) = delete;

	BattleSound(BattleSound&&) noexcept = delete;
	BattleSound& operator=(BattleSound&&) noexcept = delete;

	/// \brief Add one playback reference
	void AddRef() noexcept {
		++refs_;
	}

	/// \brief Release one playback/owner reference
	///
	/// The virtual DestroyResource() hook is called only on the transition
	/// from one reference to zero. Release calls are still counted so tests
	/// can detect an extra terminal path.
	void Release() noexcept {
		++release_calls_;
		if (refs_ == 0)
			return;

		--refs_;
		if (refs_ == 0)
			DestroyResource();
	}

	/// \brief Current reference count
	int UseCount() const noexcept {
		return refs_;
	}

	/// \brief Number of Release() calls, including accidental extra calls
	int ReleaseCallCount() const noexcept {
		return release_calls_;
	}

	/// \brief Whether DestroyResource() reached the zero-reference transition
	bool IsDestroyed() const noexcept {
		return destroyed_;
	}

	/// \brief Stable resource identifier used in diagnostics and tests
	const std::string& GetId() const noexcept {
		return id_;
	}

protected:
	/// \brief Destroy the native audio resource when the last reference is released
	virtual void DestroyResource() noexcept {
		destroyed_ = true;
	}

private:
	std::string id_;
	int refs_;
	int release_calls_ = 0;
	bool destroyed_ = false;
};

////////////////////////////////////////////////////////////
/// \brief Identity of one BattleSoundPlayer playback
///
/// The id is monotonic for the player. The channel is the mixer channel
/// assigned to that playback. A stale terminal event carrying an old id
/// cannot complete a newer playback on the same channel.
///
////////////////////////////////////////////////////////////
struct BattlePlaybackHandle {
	std::uint64_t id = 0; ///< Monotonic playback identity; zero means invalid
	int channel = -1;     ///< Assigned mixer channel

	bool IsValid() const noexcept {
		return id != 0;
	}

	bool operator==(const BattlePlaybackHandle& other) const noexcept {
		return id == other.id && channel == other.channel;
	}

	bool operator!=(const BattlePlaybackHandle& other) const noexcept {
		return !(*this == other);
	}
};

////////////////////////////////////////////////////////////
/// \brief Options for starting a battle sound
///
////////////////////////////////////////////////////////////
struct BattlePlaybackOptions {
	int channel = -1;       ///< Requested channel, or -1 to allocate a free channel
	int loops = 0;          ///< SDL_mixer loops value: 0 plays once
	int fade_in_ms = 0;     ///< Optional fade-in duration
};

////////////////////////////////////////////////////////////
/// \brief Why a playback reached its terminal transition
///
////////////////////////////////////////////////////////////
enum class BattleFinishReason {
	ChannelFinished, ///< Backend channel-finished callback (natural end or fade/halt completion)
	Replaced,        ///< A new playback replaced an active channel whose backend did not report completion
	Destroyed        ///< Player destruction terminated a still-active playback
};

////////////////////////////////////////////////////////////
/// \brief Immutable notification for one accepted terminal transition
///
////////////////////////////////////////////////////////////
struct BattleFinishEvent {
	BattlePlaybackHandle handle;
	int channel = -1;
	BattleFinishReason reason = BattleFinishReason::ChannelFinished;
};

////////////////////////////////////////////////////////////
/// \brief Minimal channel audio backend required by BattleSoundPlayer
///
/// Implement this interface for SDL2pp::Mixer or for a deterministic test
/// double. Channel-finished notifications are delivered to
/// BattleSoundPlayer::OnChannelFinished() using the existing one-int
/// callback shape.
///
////////////////////////////////////////////////////////////
class BattleChannelBackend {
public:
	virtual ~BattleChannelBackend() = default;

	/// \brief Start a sound on an explicit channel
	/// \returns Zero on success, non-zero on failure
	virtual int PlayChannel(int channel, BattleSound& sound, int loops, int fade_in_ms) = 0;

	/// \brief Begin fading a channel out
	/// \returns Number of channels scheduled for fade-out
	virtual int FadeOutChannel(int channel, int milliseconds) = 0;

	/// \brief Stop a channel immediately
	virtual void HaltChannel(int channel) = 0;
};

////////////////////////////////////////////////////////////
/// \brief Serializes battle-sound terminal paths and channel ownership
///
/// The player keeps one active session per mixer channel and a monotonic
/// playback id. Every completion source - natural end, fade-out end,
/// explicit stop, replacement, or destruction - converges on the same
/// idempotent terminal transition. A repeated channel callback for an
/// already empty slot is ignored, and a terminal notification for an old
/// handle cannot affect the latest playback.
///
/// The public channel callback remains `void(int)`, matching
/// SDL2pp::Mixer::ChannelFinishedHandler and Mix_ChannelFinished. The
/// player is intended to be driven from one event/owner thread or from a
/// queue that marshals SDL_mixer callbacks; its state transitions are
/// deliberately explicit and deterministic.
///
////////////////////////////////////////////////////////////
class BattleSoundPlayer {
public:
	/// \brief Existing SDL_mixer channel callback signature
	using ChannelFinishedHandler = void (*)(int);

	/// \brief Optional observer for handle-aware terminal events
	using FinishEventHandler = std::function<void(const BattleFinishEvent&)>;

	////////////////////////////////////////////////////////////
	/// \brief Construct a player with a fixed number of mixer channels
	///
	/// \param backend Audio backend used for playback and fade operations
	/// \param channel_count Number of channels already allocated by the mixer
	/// \param channel_finished_handler Optional raw `void(int)` callback
	/// \param finish_event_handler Optional handle-aware event observer
	///
	////////////////////////////////////////////////////////////
	BattleSoundPlayer(
		BattleChannelBackend& backend,
		int channel_count,
		ChannelFinishedHandler channel_finished_handler = nullptr,
		FinishEventHandler finish_event_handler = nullptr
	) : backend_(backend), channel_count_(channel_count), channel_finished_handler_(channel_finished_handler), finish_event_handler_(std::move(finish_event_handler)) {
		if (channel_count_ <= 0)
			throw std::invalid_argument("BattleSoundPlayer channel count must be positive");

		channels_.resize(static_cast<std::size_t>(channel_count_));
	}

	/// \brief Release all playback references and stop active channels
	~BattleSoundPlayer() {
		for (int channel = 0; channel < channel_count_; ++channel) {
			if (!channels_[static_cast<std::size_t>(channel)].active)
				continue;

			backend_.HaltChannel(channel);

			// A synchronous backend callback may already have completed the
			// session through OnChannelFinished(). Otherwise use the same
			// terminal transition for destruction.
			if (channels_[static_cast<std::size_t>(channel)].active)
				TerminateLocked(channel, BattleFinishReason::Destroyed);
		}
	}

	BattleSoundPlayer(const BattleSoundPlayer&) = delete;
	BattleSoundPlayer& operator=(const BattleSoundPlayer&) = delete;

	BattleSoundPlayer(BattleSoundPlayer&&) = delete;
	BattleSoundPlayer& operator=(BattleSoundPlayer&&) = delete;

	////////////////////////////////////////////////////////////
	/// \brief Start a battle sound and return its explicit handle
	///
	/// With options.channel == -1, the first idle channel is allocated.
	/// An explicit occupied channel replaces its current session. Backends
	/// that stop the old channel synchronously deliver its channel-finished
	/// callback before Play() returns; otherwise the replacement is completed
	/// through the common terminal path.
	///
	////////////////////////////////////////////////////////////
	BattlePlaybackHandle Play(BattleSound& sound, const BattlePlaybackOptions& options = {}) {
		if (options.channel < -1 || options.channel >= channel_count_)
			throw std::out_of_range("BattleSoundPlayer channel is outside the allocated channel count");

		int channel = options.channel;
		if (channel == -1) {
			for (int candidate = 0; candidate < channel_count_; ++candidate) {
				if (!channels_[static_cast<std::size_t>(candidate)].active) {
					channel = candidate;
					break;
				}
			}

			if (channel == -1)
				throw std::runtime_error("No free battle sound channel");
		}

		const std::uint64_t playback_id = next_playback_id_++;
		BattlePlaybackHandle handle{playback_id, channel};
		Session& slot = channels_[static_cast<std::size_t>(channel)];

		sound.AddRef();

		const int result = backend_.PlayChannel(channel, sound, options.loops, options.fade_in_ms);
		if (result != 0) {
			sound.Release();
			throw std::runtime_error("Battle channel playback failed");
		}

		// If this call replaced an active session and the backend did not
		// deliver its terminal callback synchronously, terminate the old
		// session now. TerminateLocked() is idempotent for the callback case.
		if (slot.active && slot.handle.id != playback_id)
			TerminateLocked(channel, BattleFinishReason::Replaced);

		slot.handle = handle;
		slot.sound = &sound;
		slot.active = true;

		return handle;
	}

	////////////////////////////////////////////////////////////
	/// \brief Fade the playback identified by handle out
	///
	/// Fade-out itself does not release the playback. The channel-finished
	/// notification after the fade is the single terminal transition.
	///
	////////////////////////////////////////////////////////////
	bool FadeOut(const BattlePlaybackHandle& handle, int milliseconds) {
		int channel = -1;
		if (!FindActiveChannel(handle, channel))
			return false;

		return backend_.FadeOutChannel(channel, milliseconds) > 0;
	}

	////////////////////////////////////////////////////////////
	/// \brief Halt the playback identified by handle
	///
	/// For SDL_mixer, Mix_HaltChannel() invokes the channel-finished
	/// callback before returning, so OnChannelFinished() performs the terminal
	/// transition. A test backend may instead emit the event explicitly.
	///
	////////////////////////////////////////////////////////////
	bool Stop(const BattlePlaybackHandle& handle) {
		int channel = -1;
		if (!FindActiveChannel(handle, channel))
			return false;

		backend_.HaltChannel(channel);
		return true;
	}

	////////////////////////////////////////////////////////////
	/// \brief Handle a channel-finished notification with the existing signature
	///
	/// This function can be used as the C-style SDL_mixer callback sink via
	/// a small static trampoline. Only the active session on the channel can
	/// be completed; repeated or stale notifications for an empty channel
	/// are ignored.
	///
	////////////////////////////////////////////////////////////
	void OnChannelFinished(int channel) {
		if (channel < 0 || channel >= channel_count_)
			return;

		Session& slot = channels_[static_cast<std::size_t>(channel)];
		if (!slot.active)
			return;

		TerminateLocked(channel, BattleFinishReason::ChannelFinished);
	}

	////////////////////////////////////////////////////////////
	/// \brief Complete a specific playback from a handle-aware event source
	///
	/// This is the idempotent entry point for internal completion paths that
	/// carry a handle, such as a fade timer closure. An old handle whose
	/// channel now belongs to a newer playback is ignored.
	///
	////////////////////////////////////////////////////////////
	void FinishPlayback(const BattlePlaybackHandle& handle, BattleFinishReason reason = BattleFinishReason::ChannelFinished) {
		if (!handle.IsValid())
			return;

		for (int channel = 0; channel < channel_count_; ++channel) {
			Session& slot = channels_[static_cast<std::size_t>(channel)];
			if (slot.active && slot.handle == handle) {
				TerminateLocked(channel, reason);
				return;
			}
		}
	}

	/// \brief Whether the handle is still the active playback on its channel
	bool IsActive(const BattlePlaybackHandle& handle) const {
		if (!handle.IsValid() || handle.channel < 0 || handle.channel >= channel_count_)
			return false;

		const Session& slot = channels_[static_cast<std::size_t>(handle.channel)];
		return slot.active && slot.handle == handle;
	}

	/// \brief Number of channels with an active playback
	int ActivePlaybackCount() const noexcept {
		int count = 0;
		for (const Session& slot : channels_) {
			if (slot.active)
				++count;
		}
		return count;
	}

	/// \brief Fixed channel count preserved from the mixer allocation
	int GetChannelCount() const noexcept {
		return channel_count_;
	}

private:
	struct Session {
		BattlePlaybackHandle handle;
		BattleSound* sound = nullptr;
		bool active = false;
	};

	bool FindActiveChannel(const BattlePlaybackHandle& handle, int& channel) const {
		if (!handle.IsValid())
			return false;

		for (int candidate = 0; candidate < channel_count_; ++candidate) {
			const Session& slot = channels_[static_cast<std::size_t>(candidate)];
			if (slot.active && slot.handle == handle) {
				channel = candidate;
				return true;
			}
		}
		return false;
	}

	// All state mutations happen in this single transition. The slot is
	// cleared before dispatching so a callback may safely start a replay.
	void TerminateLocked(int channel, BattleFinishReason reason) {
		Session& slot = channels_[static_cast<std::size_t>(channel)];
		if (!slot.active)
			return;

		const BattleFinishEvent event{slot.handle, channel, reason};
		BattleSound* sound = slot.sound;

		slot = Session{};

		// The playback lease is released once, after the session identity has
		// been removed. A duplicate event now sees an empty slot and cannot
		// release the same clip again.
		if (sound != nullptr)
			sound->Release();

		if (channel_finished_handler_ != nullptr)
			channel_finished_handler_(channel);

		if (finish_event_handler_ != nullptr)
			finish_event_handler_(event);
	}

	BattleChannelBackend& backend_;
	int channel_count_;
	ChannelFinishedHandler channel_finished_handler_;
	FinishEventHandler finish_event_handler_;
	std::vector<Session> channels_;
	std::uint64_t next_playback_id_ = 1;
};

} // namespace SDL2pp

#endif // SDL2PP_BATTLE_SOUND_PLAYER_HH
