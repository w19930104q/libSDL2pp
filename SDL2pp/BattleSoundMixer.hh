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

#ifndef SDL2PP_BATTLE_SOUND_MIXER_HH
#define SDL2PP_BATTLE_SOUND_MIXER_HH

#include <exception>
#include <string>
#include <utility>

#include <SDL2pp/BattleSoundPlayer.hh>
#include <SDL2pp/Chunk.hh>
#include <SDL2pp/Mixer.hh>

namespace SDL2pp {

////////////////////////////////////////////////////////////
/// \brief BattleSound adapter for an owned SDL2pp::Chunk
///
/// The Chunk remains owned by the game or another RAII object. The player
/// only adds/removes playback leases; reaching the final lease does not
/// free the Chunk because this adapter does not own it.
///
////////////////////////////////////////////////////////////
class SdlBattleSound : public BattleSound {
public:
	explicit SdlBattleSound(Chunk& chunk, std::string id = "SDL2pp::Chunk")
		: BattleSound(std::move(id)), chunk_(chunk) {
	}

	/// \brief Get the wrapped SDL2pp chunk
	Chunk& GetChunk() const noexcept {
		return chunk_;
	}

protected:
	// The external Chunk owner is responsible for Mix_FreeChunk through
	// SDL2pp::Chunk's destructor.
	void DestroyResource() noexcept override {
	}

	Chunk& chunk_;
};

////////////////////////////////////////////////////////////
/// \brief BattleChannelBackend implementation backed by SDL2pp::Mixer
///
////////////////////////////////////////////////////////////
class SdlBattleChannelBackend : public BattleChannelBackend {
public:
	explicit SdlBattleChannelBackend(Mixer& mixer) : mixer_(mixer) {
	}

	int PlayChannel(int channel, BattleSound& sound, int loops, int fade_in_ms) override {
		SdlBattleSound& sdl_sound = static_cast<SdlBattleSound&>(sound);

		try {
			if (fade_in_ms > 0)
				mixer_.FadeInChannel(channel, sdl_sound.GetChunk(), loops, fade_in_ms);
			else
				mixer_.PlayChannel(channel, sdl_sound.GetChunk(), loops);
		} catch (const std::exception&) {
			return -1;
		}

		return 0;
	}

	int FadeOutChannel(int channel, int milliseconds) override {
		return mixer_.FadeOutChannel(channel, milliseconds);
	}

	void HaltChannel(int channel) override {
		mixer_.HaltChannel(channel);
	}

private:
	Mixer& mixer_;
};

namespace detail {

inline BattleSoundPlayer*& ActiveBattleSoundPlayer() {
	// SDL_mixer has one process-global channel callback and no user-data
	// parameter. A battle sound installation therefore owns this bridge for
	// the lifetime of the attached player.
	static BattleSoundPlayer* active_player = nullptr;
	return active_player;
}

inline void BattleSoundChannelFinishedBridge(int channel) {
	BattleSoundPlayer* player = ActiveBattleSoundPlayer();
	if (player != nullptr)
		player->OnChannelFinished(channel);
}

} // namespace detail

////////////////////////////////////////////////////////////
/// \brief Install the existing `void(int)` SDL_mixer callback bridge
///
/// The bridge forwards Mix_ChannelFinished events to the BattleSoundPlayer
/// using its channel-only OnChannelFinished() sink. The player's optional
/// raw handler and handle-aware observer then receive only accepted
/// terminal transitions.
///
/// \note SDL_mixer supports one global channel finished callback. Attach
///       one BattleSoundPlayer per Mixer/audio process.
///
////////////////////////////////////////////////////////////
inline void AttachBattleSoundChannelCallback(Mixer& mixer, BattleSoundPlayer& player) {
	detail::ActiveBattleSoundPlayer() = &player;
	mixer.SetChannelFinishedHandler(&detail::BattleSoundChannelFinishedBridge);
}

////////////////////////////////////////////////////////////
/// \brief RAII guard that removes the battle channel callback on scope exit
///
////////////////////////////////////////////////////////////
class BattleSoundChannelCallbackGuard {
public:
	BattleSoundChannelCallbackGuard(Mixer& mixer, BattleSoundPlayer& player)
		: mixer_(mixer), previous_player_(detail::ActiveBattleSoundPlayer()) {
		detail::ActiveBattleSoundPlayer() = &player;
		mixer_.SetChannelFinishedHandler(&detail::BattleSoundChannelFinishedBridge);
	}

	~BattleSoundChannelCallbackGuard() {
		detail::ActiveBattleSoundPlayer() = previous_player_;
		mixer_.RemoveChannelFinishedHandler();
	}

	BattleSoundChannelCallbackGuard(const BattleSoundChannelCallbackGuard&) = delete;
	BattleSoundChannelCallbackGuard& operator=(const BattleSoundChannelCallbackGuard&) = delete;

private:
	Mixer& mixer_;
	BattleSoundPlayer* previous_player_;
};

} // namespace SDL2pp

#endif // SDL2PP_BATTLE_SOUND_MIXER_HH
