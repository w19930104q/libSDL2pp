#include <SDL2pp/BattleSoundPlayer.hh>

#include <cstdint>
#include <type_traits>
#include <iostream>
#include <string>
#include <functional>
#include <vector>

namespace {

int g_failures = 0;
std::vector<int> g_raw_channel_callbacks;

void RecordRawChannelFinished(int channel) {
	g_raw_channel_callbacks.push_back(channel);
}

struct EventRecord {
	std::uint64_t playback_id;
	int channel;
	int reason;
};

class ScriptedSound : public SDL2pp::BattleSound {
public:
	explicit ScriptedSound(const std::string& id) : BattleSound(id) {
	}
};

class ScriptedBackend : public SDL2pp::BattleChannelBackend {
public:
	std::vector<std::string> operations;
	int play_count = 0;
	int fade_out_count = 0;
	int halt_count = 0;
	bool emit_finished_on_play = false;
	bool emit_finished_on_halt = false;
	std::function<void(int)> finished_sink;

	int PlayChannel(int channel, SDL2pp::BattleSound& sound, int loops, int fade_in_ms) override {
		++play_count;
		operations.push_back(
			"play channel=" + std::to_string(channel) +
			" sound=" + sound.GetId() +
			" loops=" + std::to_string(loops) +
			" fade_in_ms=" + std::to_string(fade_in_ms)
		);

		if (emit_finished_on_play && finished_sink)
			finished_sink(channel);

		return 0;
	}

	int FadeOutChannel(int channel, int milliseconds) override {
		++fade_out_count;
		operations.push_back(
			"fade_out channel=" + std::to_string(channel) +
			" ms=" + std::to_string(milliseconds)
		);
		return 1;
	}

	void HaltChannel(int channel) override {
		++halt_count;
		operations.push_back("halt channel=" + std::to_string(channel));

		if (emit_finished_on_halt && finished_sink)
			finished_sink(channel);
	}
};

template <typename Actual, typename Expected>
void ExpectEqual(const Actual& actual, const Expected& expected, const char* expression, int line) {
	if (!(actual == expected)) {
		std::cerr << "FAIL: " << expression << " at line " << line << "\n";
		++g_failures;
	}
}

void ExpectTrue(bool value, const char* expression, int line) {
	if (!value) {
		std::cerr << "FAIL: " << expression << " at line " << line << "\n";
		++g_failures;
	}
}

#define EXPECT_EQ(actual, expected) ExpectEqual((actual), (expected), #actual " == " #expected, __LINE__)
#define EXPECT_TRUE(condition) ExpectTrue(static_cast<bool>(condition), #condition, __LINE__)

void TestSameChannelInterleaving() {
	std::cout << "\n[1] Fixed same-channel fade/natural/duplicate/replay sequence\n";
	g_raw_channel_callbacks.clear();
	std::vector<EventRecord> events;
	ScriptedBackend backend;
	ScriptedSound sound("battle-hit");

	SDL2pp::BattleSoundPlayer player(
		backend,
		2,
		&RecordRawChannelFinished,
		[&](const SDL2pp::BattleFinishEvent& event) {
			events.push_back({event.handle.id, event.channel, static_cast<int>(event.reason)});
		}
	);

	EXPECT_EQ(player.GetChannelCount(), 2);

	SDL2pp::BattlePlaybackOptions first_options;
	first_options.channel = 0;

	const SDL2pp::BattlePlaybackHandle first = player.Play(sound, first_options);
	EXPECT_TRUE(first.IsValid());
	EXPECT_EQ(first.id, 1U);
	EXPECT_EQ(first.channel, 0);
	EXPECT_EQ(sound.UseCount(), 2);
	EXPECT_EQ(player.ActivePlaybackCount(), 1);
	EXPECT_EQ(backend.operations.back(), "play channel=0 sound=battle-hit loops=0 fade_in_ms=0");

	// Fade-out starts the second termination source, but does not release yet.
	EXPECT_TRUE(player.FadeOut(first, 40));
	EXPECT_EQ(backend.operations.back(), "fade_out channel=0 ms=40");

	// Natural completion reaches the existing void(int) callback path.
	player.OnChannelFinished(0);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0}));
	EXPECT_EQ(events.size(), 1U);
	EXPECT_EQ(events[0].playback_id, 1U);
	EXPECT_EQ(events[0].channel, 0);
	EXPECT_EQ(events[0].reason, static_cast<int>(SDL2pp::BattleFinishReason::ChannelFinished));
	EXPECT_EQ(sound.ReleaseCallCount(), 1);
	EXPECT_EQ(sound.UseCount(), 1);
	EXPECT_TRUE(!sound.IsDestroyed());
	EXPECT_EQ(player.ActivePlaybackCount(), 0);
	EXPECT_TRUE(!player.IsActive(first));

	// The fade path and a repeated mixer event can both arrive after the
	// first terminal transition. They must be no-ops.
	player.OnChannelFinished(0);
	player.FinishPlayback(first);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0}));
	EXPECT_EQ(events.size(), 1U);
	EXPECT_EQ(sound.ReleaseCallCount(), 1);

	// Continuous replay reuses the returned channel and gets a new identity.
	SDL2pp::BattlePlaybackOptions replay_options;
	replay_options.channel = 0;
	const SDL2pp::BattlePlaybackHandle second = player.Play(sound, replay_options);
	EXPECT_EQ(second.id, 2U);
	EXPECT_EQ(second.channel, 0);
	EXPECT_EQ(backend.play_count, 2);
	EXPECT_EQ(sound.UseCount(), 2);
	EXPECT_TRUE(player.IsActive(second));
	EXPECT_EQ(player.ActivePlaybackCount(), 1);

	// A stale completion for the old handle arrives after the latest replay.
	player.FinishPlayback(first, SDL2pp::BattleFinishReason::Replaced);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0}));
	EXPECT_EQ(events.size(), 1U);
	EXPECT_EQ(sound.ReleaseCallCount(), 1);
	EXPECT_TRUE(player.IsActive(second));

	// The latest replay has exactly one accepted terminal event.
	player.OnChannelFinished(0);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0, 0}));
	EXPECT_EQ(events.size(), 2U);
	EXPECT_EQ(events[1].playback_id, 2U);
	EXPECT_EQ(events[1].reason, static_cast<int>(SDL2pp::BattleFinishReason::ChannelFinished));
	EXPECT_EQ(sound.ReleaseCallCount(), 2);
	EXPECT_EQ(sound.UseCount(), 1);
	EXPECT_EQ(player.ActivePlaybackCount(), 0);

	// Duplicate completion for the latest playback is also idempotent.
	player.OnChannelFinished(0);
	player.FinishPlayback(second);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0, 0}));
	EXPECT_EQ(events.size(), 2U);
	EXPECT_EQ(sound.ReleaseCallCount(), 2);

	// The loader's original reference is released once after all playbacks.
	sound.Release();
	EXPECT_EQ(sound.ReleaseCallCount(), 3);
	EXPECT_TRUE(sound.IsDestroyed());

	std::cout << "  raw channel callbacks: [0, 0]\n";
	std::cout << "  accepted playback events: [1 -> ch0, 2 -> ch0]\n";
	std::cout << "  clip releases: 2 playback leases + 1 owner lease\n";
}

void TestParallelChannelsAndReuse() {
	std::cout << "\n[2] Fixed overlapping fade/replay sequence across two channels\n";
	g_raw_channel_callbacks.clear();
	std::vector<EventRecord> events;
	ScriptedBackend backend;
	ScriptedSound sound("battle-slash");

	SDL2pp::BattleSoundPlayer player(
		backend,
		2,
		&RecordRawChannelFinished,
		[&](const SDL2pp::BattleFinishEvent& event) {
			events.push_back({event.handle.id, event.channel, static_cast<int>(event.reason)});
		}
	);

	const SDL2pp::BattlePlaybackHandle first = player.Play(sound);
	EXPECT_EQ(first.channel, 0);
	EXPECT_EQ(first.id, 1U);
	EXPECT_TRUE(player.FadeOut(first, 25));

	// Replay while the first channel is still fading allocates the second channel.
	const SDL2pp::BattlePlaybackHandle second = player.Play(sound);
	EXPECT_EQ(second.id, 2U);
	EXPECT_EQ(second.channel, 1);
	EXPECT_EQ(player.ActivePlaybackCount(), 2);
	EXPECT_EQ(sound.UseCount(), 3);

	// Old channel terminates and its duplicate/stale paths are absorbed.
	player.OnChannelFinished(0);
	player.OnChannelFinished(0);
	player.FinishPlayback(first);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0}));
	EXPECT_EQ(events.size(), 1U);
	EXPECT_EQ(events[0].playback_id, 1U);
	EXPECT_EQ(sound.ReleaseCallCount(), 1);
	EXPECT_EQ(sound.UseCount(), 2);
	EXPECT_TRUE(player.IsActive(second));
	EXPECT_EQ(player.ActivePlaybackCount(), 1);

	// Returned channel 0 is reused by the next replay.
	const SDL2pp::BattlePlaybackHandle third = player.Play(sound);
	EXPECT_EQ(third.id, 3U);
	EXPECT_EQ(third.channel, 0);
	EXPECT_EQ(player.ActivePlaybackCount(), 2);

	// Complete newer channel 0 before older channel 1 to make the order fixed.
	player.OnChannelFinished(0);
	player.OnChannelFinished(1);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0, 0, 1}));
	EXPECT_EQ(events.size(), 3U);
	EXPECT_EQ(events[0].playback_id, 1U);
	EXPECT_EQ(events[1].playback_id, 3U);
	EXPECT_EQ(events[1].channel, 0);
	EXPECT_EQ(events[2].playback_id, 2U);
	EXPECT_EQ(events[2].channel, 1);
	EXPECT_EQ(sound.ReleaseCallCount(), 3);
	EXPECT_EQ(sound.UseCount(), 1);
	EXPECT_EQ(player.ActivePlaybackCount(), 0);

	player.OnChannelFinished(0);
	player.OnChannelFinished(1);
	player.FinishPlayback(second);
	player.FinishPlayback(third);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0, 0, 1}));
	EXPECT_EQ(events.size(), 3U);
	EXPECT_EQ(sound.ReleaseCallCount(), 3);

	EXPECT_EQ(backend.operations, std::vector<std::string>({
		"play channel=0 sound=battle-slash loops=0 fade_in_ms=0",
		"fade_out channel=0 ms=25",
		"play channel=1 sound=battle-slash loops=0 fade_in_ms=0",
		"play channel=0 sound=battle-slash loops=0 fade_in_ms=0",
	}));

	sound.Release();
	EXPECT_TRUE(sound.IsDestroyed());

	std::cout << "  raw channel callbacks: [0(a), 0(c), 1(b)]\n";
	std::cout << "  channel operations: 0 play/fade, 1 play, 0 reuse play\n";
}

void TestSynchronousReplacementCallback() {
	std::cout << "\n[3] SDL-style synchronous callback during same-channel replay\n";
	g_raw_channel_callbacks.clear();
	std::vector<EventRecord> events;
	ScriptedBackend backend;
	ScriptedSound sound("replacement");

	SDL2pp::BattleSoundPlayer player(
		backend,
		1,
		&RecordRawChannelFinished,
		[&](const SDL2pp::BattleFinishEvent& event) {
			events.push_back({event.handle.id, event.channel, static_cast<int>(event.reason)});
		}
	);

	backend.finished_sink = [&](int channel) { player.OnChannelFinished(channel); };
	backend.emit_finished_on_play = true;

	const SDL2pp::BattlePlaybackHandle first = player.Play(sound);
	EXPECT_EQ(first.id, 1U);

	SDL2pp::BattlePlaybackOptions options;
	options.channel = 0;
	const SDL2pp::BattlePlaybackHandle second = player.Play(sound, options);
	EXPECT_EQ(second.id, 2U);
	EXPECT_TRUE(player.IsActive(second));

	// The old session's callback was dispatched inside the replacement Play.
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0}));
	EXPECT_EQ(events.size(), 1U);
	EXPECT_EQ(events[0].playback_id, 1U);
	EXPECT_EQ(events[0].reason, static_cast<int>(SDL2pp::BattleFinishReason::ChannelFinished));
	EXPECT_EQ(sound.ReleaseCallCount(), 1);
	EXPECT_EQ(sound.UseCount(), 2);

	player.OnChannelFinished(0);
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0, 0}));
	EXPECT_EQ(events.size(), 2U);
	EXPECT_EQ(events[1].playback_id, 2U);
	EXPECT_EQ(sound.ReleaseCallCount(), 2);

	sound.Release();
	EXPECT_TRUE(sound.IsDestroyed());
}

void TestReplacementWithoutBackendCallback() {
	std::cout << "\n[4] Replacement fallback uses the same terminal transition\n";
	g_raw_channel_callbacks.clear();
	std::vector<EventRecord> events;
	ScriptedBackend backend;
	ScriptedSound sound("fallback");

	SDL2pp::BattleSoundPlayer player(
		backend,
		1,
		&RecordRawChannelFinished,
		[&](const SDL2pp::BattleFinishEvent& event) {
			events.push_back({event.handle.id, event.channel, static_cast<int>(event.reason)});
		}
	);

	const SDL2pp::BattlePlaybackHandle first = player.Play(sound);
	SDL2pp::BattlePlaybackOptions options;
	options.channel = 0;
	const SDL2pp::BattlePlaybackHandle second = player.Play(sound, options);

	EXPECT_EQ(first.id, 1U);
	EXPECT_EQ(second.id, 2U);
	EXPECT_TRUE(player.IsActive(second));
	EXPECT_EQ(g_raw_channel_callbacks, std::vector<int>({0}));
	EXPECT_EQ(events.size(), 1U);
	EXPECT_EQ(events[0].playback_id, 1U);
	EXPECT_EQ(events[0].reason, static_cast<int>(SDL2pp::BattleFinishReason::Replaced));
	EXPECT_EQ(sound.ReleaseCallCount(), 1);

	player.OnChannelFinished(0);
	EXPECT_EQ(events.size(), 2U);
	EXPECT_EQ(events[1].playback_id, 2U);
	EXPECT_EQ(sound.ReleaseCallCount(), 2);

	sound.Release();
}

void TestDestructionTerminatesActivePlayback() {
	std::cout << "\n[5] Destruction returns backend channels and releases leases\n";
	ScriptedBackend backend;
	ScriptedSound sound("destruction");
	int observer_events = 0;

	{
		SDL2pp::BattleSoundPlayer player(
			backend,
			1,
			nullptr,
			[&](const SDL2pp::BattleFinishEvent&) { ++observer_events; }
		);
		const SDL2pp::BattlePlaybackHandle handle = player.Play(sound);
		EXPECT_TRUE(player.IsActive(handle));
		EXPECT_EQ(sound.UseCount(), 2);
	}

	EXPECT_EQ(backend.halt_count, 1);
	EXPECT_EQ(sound.ReleaseCallCount(), 1);
	EXPECT_EQ(sound.UseCount(), 1);
	EXPECT_EQ(observer_events, 1);
}

} // namespace

int main() {
	static_assert(std::is_same_v<SDL2pp::BattleSoundPlayer::ChannelFinishedHandler, void (*)(int)>,
	              "The existing channel callback signature must remain void(int)");

	std::cout << "Battle sound lifecycle fixed interleaved event checks\n";
	TestSameChannelInterleaving();
	TestParallelChannelsAndReuse();
	TestSynchronousReplacementCallback();
	TestReplacementWithoutBackendCallback();
	TestDestructionTerminatesActivePlayback();

	if (g_failures == 0) {
		std::cout << "\nAll battle sound sequence checks passed.\n";
		return 0;
	}

	std::cerr << "\n" << g_failures << " battle sound sequence check(s) failed.\n";
	return 1;
}
