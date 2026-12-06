#include "wallflow/settings_form.hpp"

#include <gtest/gtest.h>

using wallflow::LoopSetting;
using wallflow::read_interval;
using wallflow::read_loop;
using wallflow::Settings;

TEST(SettingsForm, TimeTextMatchesTheSettingsFile) {
    EXPECT_EQ(wallflow::time_text(90.0), L"1:30");
    EXPECT_EQ(wallflow::time_text(2.5), L"0:02.5");
    EXPECT_EQ(wallflow::time_text(std::optional<double>{}), L"");
}

TEST(SettingsForm, SecondsTextIsAPlainNumber) {
    EXPECT_EQ(wallflow::seconds_text(300), L"300");
    EXPECT_EQ(wallflow::seconds_text(2.5), L"2.5");
    EXPECT_EQ(wallflow::seconds_text(10.005), L"10.005");
    EXPECT_EQ(wallflow::seconds_text(0), L"0");
}

TEST(SettingsForm, IntervalAcceptsTimesAndTrimsSpaces) {
    EXPECT_EQ(read_interval(L"5:00").seconds, 300);
    EXPECT_EQ(read_interval(L"  90 ").seconds, 90);
    EXPECT_EQ(read_interval(L"1:00:00").seconds, 3600);
}

TEST(SettingsForm, IntervalExplainsWhatIsWrong) {
    EXPECT_FALSE(read_interval(L"").seconds);
    EXPECT_FALSE(read_interval(L"").error.empty());
    EXPECT_FALSE(read_interval(L"five").seconds);
    EXPECT_NE(read_interval(L"five").error.find(L"Not a number"), std::wstring::npos);
    EXPECT_FALSE(read_interval(L"0:05").seconds);  // under the 10 s minimum
    EXPECT_NE(read_interval(L"0:05").error.find(L"10 seconds"), std::wstring::npos);
}

TEST(SettingsForm, LoopFieldsMayBeEmpty) {
    EXPECT_EQ(read_loop(L"", L"").loop, LoopSetting{});
    EXPECT_EQ(read_loop(L"0:02", L"").loop, (LoopSetting{2.0, std::nullopt}));
    EXPECT_EQ(read_loop(L" ", L"5").loop, (LoopSetting{std::nullopt, 5.0}));
    EXPECT_EQ(read_loop(L"0:02", L"0:05.5").loop, (LoopSetting{2.0, 5.5}));
}

TEST(SettingsForm, LoopFieldsRejectBadTimesAndTooShortLoops) {
    EXPECT_NE(read_loop(L"abc", L"").error.find(L"start"), std::wstring::npos);
    EXPECT_NE(read_loop(L"", L"1:7x").error.find(L"end"), std::wstring::npos);
    EXPECT_FALSE(read_loop(L"0:05", L"0:02").loop);    // end before start
    EXPECT_FALSE(read_loop(L"3", L"3.4").loop);        // shorter than half a second
    EXPECT_TRUE(read_loop(L"3", L"3.5").loop);
}

TEST(SettingsForm, SetLoopReplacesAnEntryThatDiffersOnlyInCase) {
    Settings settings;
    settings.loops[L"Clip.MP4"] = {1.0, 2.0};
    wallflow::set_loop(settings, L"clip.mp4", {3.0, 6.0});
    ASSERT_EQ(settings.loops.size(), 1u);
    EXPECT_EQ(settings.loops.at(L"clip.mp4"), (LoopSetting{3.0, 6.0}));
}

TEST(SettingsForm, EmptyLoopRemovesTheEntry) {
    Settings settings;
    settings.loops[L"clip.mp4"] = {1.0, 2.0};
    settings.loops[L"other.mp4"] = {1.0, 2.0};
    wallflow::set_loop(settings, L"CLIP.mp4", {});
    EXPECT_EQ(settings.loops.count(L"clip.mp4"), 0u);
    EXPECT_EQ(settings.loops.size(), 1u);
}

TEST(SettingsForm, VideoRowsShowEachVideosLoop) {
    Settings settings;
    settings.loops[L"b.mp4"] = {2.0, std::nullopt};
    const auto rows = wallflow::video_rows({L"C:\\v\\a.mp4", L"C:\\v\\B.MP4"}, settings, 1);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].name, L"a.mp4");
    EXPECT_EQ(rows[0].start, L"");
    EXPECT_EQ(rows[1].name, L"B.MP4");
    EXPECT_EQ(rows[1].start, L"0:02");  // matched ignoring case
    EXPECT_EQ(rows[1].end, L"");
}

TEST(SettingsForm, SetCompatibleReplacesAnEntryThatDiffersOnlyInCase) {
    Settings settings;
    settings.compatible_decoding.insert(L"Clip.MP4");
    wallflow::set_compatible(settings, L"clip.mp4", true);
    EXPECT_EQ(settings.compatible_decoding.size(), 1u);
    EXPECT_TRUE(settings.compatible_for(L"CLIP.mp4"));
    wallflow::set_compatible(settings, L"CLIP.MP4", false);
    EXPECT_TRUE(settings.compatible_decoding.empty());
    const auto rows = wallflow::video_rows({L"clip.mp4"}, settings, 1);
    EXPECT_FALSE(rows[0].compatible);
}

TEST(SettingsForm, OnlyVideoRowIgnoresCase) {
    Settings settings;
    settings.only_video = L"CLIP.mp4";
    settings.compatible_decoding.insert(L"clip.mp4");
    const auto rows = wallflow::video_rows({L"C:/v/clip.MP4", L"C:/v/other.mp4"}, settings, 1);
    EXPECT_TRUE(rows[0].only);
    EXPECT_FALSE(rows[1].only);
    EXPECT_EQ(wallflow::options_text(rows[0]), L"Only, compatible");
    EXPECT_EQ(wallflow::options_text(rows[1]), L"");
    EXPECT_EQ(wallflow::options_text({L"a", L"", L"", true, false}), L"Compatible");
    EXPECT_EQ(wallflow::options_text({L"a", L"", L"", false, true}), L"Only this");
}

TEST(SettingsForm, TimeFieldsTakeDigitsAndColon) {
    using wallflow::time_char_allowed;
    for (const wchar_t c : std::wstring(L"0123456789:")) {
        EXPECT_TRUE(time_char_allowed(c, false));
        EXPECT_TRUE(time_char_allowed(c, true));
    }
    EXPECT_FALSE(time_char_allowed(L'.', false));  // the duration: whole seconds
    EXPECT_TRUE(time_char_allowed(L'.', true));    // loop fields: 4.5
    for (const wchar_t c : std::wstring(L"a -+,e")) {
        EXPECT_FALSE(time_char_allowed(c, true));
    }
}

TEST(SettingsForm, PasteTakesATimeOrNothing) {
    using wallflow::pasted_time_text;
    EXPECT_EQ(pasted_time_text(L" 5:00 \r\n", false), L"5:00");  // copied with a line end
    EXPECT_EQ(pasted_time_text(L"4.5", true), L"4.5");
    EXPECT_FALSE(pasted_time_text(L"4.5", false));  // not 45
    EXPECT_FALSE(pasted_time_text(L"5 min", false));
    EXPECT_FALSE(pasted_time_text(L"-3", true));
    EXPECT_EQ(pasted_time_text(L"", true), L"");
}

TEST(SettingsForm, OnlyChoicePerGroup) {
    wallflow::Settings s;
    EXPECT_EQ(wallflow::only_choice(s, L"a.mp4"), std::nullopt);

    wallflow::set_only_choice(s, L"a.mp4", std::wstring(L"B"));  // only on Video B
    EXPECT_EQ(s.only_videos, (std::map<std::wstring, std::wstring>{{L"B", L"a.mp4"}}));
    EXPECT_EQ(wallflow::only_choice(s, L"A.MP4"), std::optional<std::wstring>(L"B"));  // case ignored
    wallflow::set_only_choice(s, L"b.mp4", std::wstring(L"B"));  // B now plays b instead
    EXPECT_EQ(s.only_videos, (std::map<std::wstring, std::wstring>{{L"B", L"b.mp4"}}));
    wallflow::set_only_choice(s, L"a.mp4", std::wstring(L"A"));
    EXPECT_EQ(s.only_videos.size(), 2u);

    auto rows = wallflow::video_rows({L"C:/v/a.mp4", L"C:/v/b.mp4"}, s, 2);
    EXPECT_EQ(wallflow::options_text(rows[0]), L"Only on A");
    EXPECT_EQ(wallflow::options_text(rows[1]), L"Only on B");
    // Back to one monitor: the window cannot show or change these, and they do not play.
    wallflow::refresh_only_marks(rows, s, 1);
    EXPECT_EQ(wallflow::options_text(rows[0]), L"");
    EXPECT_EQ(wallflow::options_text(rows[1]), L"");
    wallflow::refresh_only_marks(rows, s, 2);
    EXPECT_EQ(wallflow::options_text(rows[1]), L"Only on B");

    // All monitors replaces the groups' own videos.
    wallflow::set_only_choice(s, L"a.mp4", std::wstring());
    EXPECT_EQ(s.only_video, L"a.mp4");
    EXPECT_TRUE(s.only_videos.empty());
    EXPECT_EQ(wallflow::only_choice(s, L"a.mp4"), std::optional<std::wstring>(L""));
    EXPECT_EQ(wallflow::only_choice(s, L"b.mp4"), std::nullopt);

    // One group turns "all monitors" off; off removes it everywhere.
    wallflow::set_only_choice(s, L"b.mp4", std::wstring(L"A"));
    EXPECT_TRUE(s.only_video.empty());
    EXPECT_EQ(s.only_videos, (std::map<std::wstring, std::wstring>{{L"A", L"b.mp4"}}));
    wallflow::set_only_choice(s, L"B.mp4", std::nullopt);
    EXPECT_TRUE(s.only_videos.empty());
}

TEST(SettingsForm, NothingRotatesWhenEveryGroupIsPinned) {
    using wallflow::MonitorGroup;
    wallflow::Settings s;
    const auto rows = wallflow::video_rows({L"C:/v/a.mp4", L"C:/v/b.mp4", L"C:/v/c.mp4"}, s, 3);
    const std::vector<MonitorGroup> groups{{L"A", {0}}, {L"B", {1}}, {L"C", {2}}};

    EXPECT_FALSE(wallflow::nothing_rotates(rows, groups, s, 3));  // nothing pinned
    s.only_videos = {{L"A", L"a.mp4"}, {L"B", L"b.mp4"}};
    EXPECT_FALSE(wallflow::nothing_rotates(rows, groups, s, 3));  // C still rotates: Shuffle counts
    s.only_videos[L"C"] = L"C.MP4";
    EXPECT_TRUE(wallflow::nothing_rotates(rows, groups, s, 3));   // all pinned (name case ignored)

    // A pin to a file that is not in the folder: that group rotates.
    s.only_videos[L"C"] = L"gone.mp4";
    EXPECT_FALSE(wallflow::nothing_rotates(rows, groups, s, 3));

    // Two groups on three monitors (1 + 3 share A): both pinned is enough.
    const std::vector<MonitorGroup> two{{L"A", {0, 2}}, {L"B", {1}}};
    EXPECT_TRUE(wallflow::nothing_rotates(rows, two, s, 3));

    // One monitor: per-monitor pins rest, so it rotates; the all-monitors video does not rotate.
    const std::vector<MonitorGroup> one{{L"A", {0}}};
    EXPECT_FALSE(wallflow::nothing_rotates(rows, one, s, 1));
    s.only_video = L"b.mp4";
    EXPECT_TRUE(wallflow::nothing_rotates(rows, one, s, 1));
    EXPECT_FALSE(wallflow::nothing_rotates(rows, {}, s, 1));  // no groups: nothing to grey
}
