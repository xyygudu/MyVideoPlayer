// All destructive-path tests use private copies, never the generated fixtures.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "mvp/source_probe.h"
#include "mvp/transcoder.h"
#include "test_support.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;
namespace fs = std::filesystem;

struct PrivateFolder {
    const fs::path dir = fs::u8path(test::MediaPath("out")) /
        ("publish-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    PrivateFolder() {
        if (!fs::create_directories(dir)) throw std::runtime_error("scratch directory collision");
    }
    ~PrivateFolder() {
        for (const auto& entry : fs::directory_iterator(dir)) {
            EXPECT_FALSE(entry.is_directory()) << "staging directory left behind: " << entry.path();
        }
        std::error_code ec;
        fs::remove_all(dir, ec);
        EXPECT_FALSE(ec) << ec.message();
    }
};

std::string Bytes(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), {});
}

TranscodeOptions VideoOnly() {
    TranscodeOptions options;
    options.video.codec_name = "libx264";
    options.video.preset = "ultrafast";
    return options;
}

void ExpectRejected(const std::string& source, const std::string& target, const TranscodeOptions& options) {
    const auto owner = std::this_thread::get_id();
    std::atomic<int> count{0};
    Transcoder t;
    t.SetInput(source);
    t.SetOutput(target, options);
    t.SetCompletionCallback([&](TranscodeResult result) {
        EXPECT_EQ(std::this_thread::get_id(), owner);
        EXPECT_EQ(result, TranscodeResult::kFailed);
        ++count;
    });
    EXPECT_FALSE(t.Start());
    EXPECT_EQ(count.load(), 1);
}

TEST(TranscoderTest, RejectsInputAliasesWithoutWritingAnyBytes) {
    PrivateFolder folder;
    const auto source = folder.dir / fs::u8path(u8"短片-A.mp4");
    fs::copy_file(fs::u8path(test::MediaPath("variable_rate.mp4")), source);
    const auto original = Bytes(source);
    ASSERT_FALSE(original.empty());
    const auto hard_link = folder.dir / "also.mp4";
    fs::create_hard_link(source, hard_link);
    std::vector<fs::path> aliases{source, fs::relative(source), hard_link};
    const auto different_case = folder.dir / fs::u8path(u8"短片-a.MP4");
    if (fs::exists(different_case)) aliases.push_back(different_case);
    std::error_code ec;
    const auto symlink = folder.dir / "link.mp4";
    fs::create_symlink(source, symlink, ec);
    if (!ec) aliases.push_back(symlink);
    for (const auto& alias : aliases) {
        SCOPED_TRACE(alias.u8string());
        ExpectRejected(source.u8string(), alias.u8string(), VideoOnly());
        EXPECT_TRUE(fs::equivalent(source, alias));
        EXPECT_TRUE(Bytes(source) == original);
    }
    ExpectRejected(source.u8string(), "file:" + source.u8string(), VideoOnly());
    EXPECT_TRUE(Bytes(source) == original);
}

TEST(TranscoderTest, InvalidSelectionsOrSetupPreserveExistingOutput) {
    PrivateFolder folder;
    const auto target = folder.dir / "existing.mp4";
    std::ofstream(target) << "old";
    ExpectRejected(test::MediaPath("audio_only.m4a"), target.u8string(), VideoOnly());
    ExpectRejected(test::MediaPath("audio_first.mp4"), target.u8string(), {});
    auto invalid = VideoOnly();
    invalid.video.codec_name = "no_such_encoder";
    ExpectRejected(test::MediaPath("audio_first.mp4"), target.u8string(), invalid);
    EXPECT_EQ(Bytes(target), "old");
}

TEST(TranscoderTest, RuntimeFailureReportsOnceAndDiscardsTheStagedMovie) {
    PrivateFolder folder;
    const auto target = folder.dir / "keep.mp4";
    std::ofstream(target) << "old";
    std::atomic<int> reports{0};
    std::promise<void> done;
    auto finished = done.get_future();
    {
        Transcoder t;
        t.SetInput(test::MediaPath("no_pictures.mp4"));
        t.SetOutput(target.u8string(), VideoOnly());
        t.SetProgressCallback([](double pct) { EXPECT_LT(pct, 100); });
        t.SetCompletionCallback([&](TranscodeResult r) {
            EXPECT_EQ(r, TranscodeResult::kFailed);
            EXPECT_EQ(Bytes(target), "old");
            if (++reports == 1) done.set_value();
        });
        ASSERT_TRUE(t.Start());
        ASSERT_EQ(finished.wait_for(5s), std::future_status::ready);
        t.Cancel();
    }
    EXPECT_EQ(reports.load(), 1);
}

TEST(TranscoderTest, OnlyReplacesDestinationAfterSuccessfulClose) {
    PrivateFolder folder;
    for (const char* name : {"output.mp4", "output.mkv"}) {
        const auto target = folder.dir / name;
        std::ofstream(target) << "old";
        std::promise<TranscodeResult> done;
        auto finished = done.get_future();
        std::vector<double> progress;
        std::thread::id mux_thread, final_thread;
        Transcoder t;
        t.SetInput(test::MediaPath("h264_aac_25fps.mp4"));
        t.SetOutput(target.u8string(), VideoOnly());
        t.SetProgressCallback([&](double pct) {
            if (progress.empty()) {
                mux_thread = std::this_thread::get_id();
                EXPECT_EQ(Bytes(target), "old");
            }
            if (pct == 100) {
                final_thread = std::this_thread::get_id();
                EXPECT_NE(mux_thread, final_thread);
                EXPECT_GT(fs::file_size(target), 3u);
            } else {
                EXPECT_EQ(std::this_thread::get_id(), mux_thread);
                EXPECT_LE(pct, 99);
            }
            progress.push_back(pct);
        });
        t.SetCompletionCallback([&](TranscodeResult r) {
            EXPECT_EQ(final_thread, std::this_thread::get_id());
            const auto info = SourceProbe::Probe(target.u8string());
            EXPECT_EQ(info.video_streams.size(), 1u);
            EXPECT_NEAR(info.duration, 6, 0.1);
            done.set_value(r);
        });
        ASSERT_TRUE(t.Start());
        ASSERT_EQ(finished.wait_for(15s), std::future_status::ready);
        EXPECT_EQ(finished.get(), TranscodeResult::kSucceeded);
        ASSERT_GT(progress.size(), 2u);
        EXPECT_EQ(progress.front(), 0.0);
        EXPECT_EQ(progress.back(), 100.0);
        EXPECT_EQ(std::count(progress.begin(), progress.end(), 100.0), 1);
        EXPECT_TRUE(std::is_sorted(progress.begin(), progress.end()));
    }
}

TEST(TranscoderTest, PublishConflictDoesNotClobberAnotherWriterOrReport100) {
    PrivateFolder folder;
    const auto target = folder.dir / "race.mp4";
    std::promise<TranscodeResult> done;
    auto finished = done.get_future();
    bool created = false;
    Transcoder t;
    t.SetInput(test::MediaPath("h264_aac_25fps.mp4"));
    t.SetOutput(target.u8string(), VideoOnly());
    t.SetProgressCallback([&](double pct) {
        EXPECT_LT(pct, 100.0);
        if (!created) {
            std::ofstream(target) << "other writer";
            created = true;
        }
    });
    t.SetCompletionCallback([&](TranscodeResult r) { done.set_value(r); });
    ASSERT_TRUE(t.Start());
    ASSERT_EQ(finished.wait_for(15s), std::future_status::ready);
    EXPECT_EQ(finished.get(), TranscodeResult::kFailed);
    EXPECT_EQ(Bytes(target), "other writer");
}

TEST(TranscoderTest, CancelAndDestructionDoNotReplaceExistingFiles) {
    PrivateFolder folder;
    const auto target = folder.dir / "cancel.mp4";
    std::ofstream(target) << "keep";
    for (bool cancel : {true, false}) {
        std::atomic<int> count{0};
        std::atomic<bool> written{false};
        const auto owner = std::this_thread::get_id();
        {
            Transcoder t;
            t.SetInput(test::MediaPath("long_30s.mp4"));
            t.SetOutput(target.u8string(), VideoOnly());
            t.SetProgressCallback([&](double pct) {
                EXPECT_LT(pct, 100);
                written = true;
            });
            t.SetCompletionCallback([&](TranscodeResult result) {
                EXPECT_EQ(result, TranscodeResult::kCancelled);
                EXPECT_EQ(std::this_thread::get_id(), owner);
                ++count;
            });
            ASSERT_TRUE(t.Start());
            ASSERT_TRUE(test::WaitUntil([&] { return written.load(); }, 5s));
            if (cancel) {
                t.Cancel();
                EXPECT_EQ(count.load(), 1);
                t.Cancel();
            }
        }
        EXPECT_EQ(count.load(), cancel ? 1 : 0);
        EXPECT_EQ(Bytes(target), "keep");
    }
}

TEST(TranscoderTest, CancelBeforeFirstPacketDoesNotPublishAnEmptyMovie) {
    PrivateFolder folder;
    const auto target = folder.dir / "early.mp4";
    auto options = VideoOnly();
    options.video.preset = "slow";
    int count = 0;
    Transcoder t;
    t.SetInput(test::MediaPath("long_30s.mp4"));
    t.SetOutput(target.u8string(), options);
    t.SetCompletionCallback([&](TranscodeResult r) {
        EXPECT_EQ(r, TranscodeResult::kCancelled);
        ++count;
    });
    ASSERT_TRUE(t.Start());
    t.Cancel();
    EXPECT_EQ(count, 1);
    EXPECT_FALSE(fs::exists(target));
}

TEST(TranscoderTest, CompletionCanRestartThenDestroyTheTranscoder) {
    PrivateFolder folder;
    std::promise<void> done;
    auto finished = done.get_future();
    std::vector<double> progress;
    int completions = 0;
    auto t = std::make_unique<Transcoder>();
    t->SetInput(test::MediaPath("untimed.h264"));
    t->SetOutput((folder.dir / "first.mp4").u8string(), VideoOnly());
    t->SetProgressCallback([&](double pct) { progress.push_back(pct); });
    t->SetCompletionCallback([&](TranscodeResult result) {
        EXPECT_EQ(result, TranscodeResult::kSucceeded);
        if (++completions == 1) {
            EXPECT_EQ(progress, std::vector<double>{100.0});  // Duration unknown.
            progress.clear();
            t->SetInput(test::MediaPath("h264_aac_25fps.mp4"));
            t->SetOutput((folder.dir / "second.mp4").u8string(), VideoOnly());
            EXPECT_TRUE(t->Start());
            return;
        }
        t.reset();
        done.set_value();
    });
    ASSERT_TRUE(t->Start());
    ASSERT_EQ(finished.wait_for(15s), std::future_status::ready);
    EXPECT_EQ(completions, 2);
    ASSERT_GT(progress.size(), 2u);
    EXPECT_EQ(progress.front(), 0);
    EXPECT_EQ(progress.back(), 100);
}

}  // namespace
}  // namespace mvp
