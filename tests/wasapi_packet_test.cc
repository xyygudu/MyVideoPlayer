#ifdef _WIN32

#include "capture/win/wasapi_packet.h"

#include <wrl/implements.h>

#include <array>
#include <chrono>
#include <future>
#include <utility>

#include <gtest/gtest.h>

#include "base/media_frame.h"

namespace mvp::capture::win {
namespace {

using namespace std::chrono_literals;
using Microsoft::WRL::Make;

constexpr WasapiFormat kStereo{48000, 2, 4, AV_SAMPLE_FMT_S16, 3};

class PacketDevice : public Microsoft::WRL::RuntimeClass<
                         Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IAudioCaptureClient> {
  public:
    STDMETHODIMP GetNextPacketSize(UINT32* frames) override {
        *frames = 2;
        return S_OK;
    }

    STDMETHODIMP GetBuffer(BYTE** data, UINT32* frames, DWORD* flags, UINT64*, UINT64* position) override {
        if (read_result != S_OK) return read_result;
        *data = silent ? nullptr : reinterpret_cast<BYTE*>(samples.data());
        *frames = 2;
        *flags = silent ? AUDCLNT_BUFFERFLAGS_SILENT : 0;
        *position = first_sample;
        return S_OK;
    }

    STDMETHODIMP ReleaseBuffer(UINT32 frames) override {
        EXPECT_EQ(frames, 2u);
        ++releases;
        samples.fill(-1);  // The device immediately reuses its storage.
        clock += release_ticks;
        return release_result;
    }

    std::array<int16_t, 4> samples{11, 22, 33, 44};
    int releases{0};
    bool silent{false};
    HRESULT read_result{S_OK};
    HRESULT release_result{S_OK};
    UINT64 first_sample{30'000'000};
    int64_t clock{30'000'000};
    int64_t release_ticks{0};
};

TEST(WasapiPacketTest, ReturnsDeviceStorageBeforeWaitingForTheConsumer) {
    auto device = Make<PacketDevice>();
    ASSERT_TRUE(device);
    device->first_sample += 50'000;
    std::promise<int> entered;
    auto releases_at_entry = entered.get_future();
    std::promise<void> resume;
    auto ready = resume.get_future();
    MediaFrame kept;
    const uint8_t* delivered = nullptr;
    const AVFrame* descriptor = nullptr;
    auto read = std::async(std::launch::async, [&] {
        const auto consume = [&](MediaFrame frame, double age) {
            EXPECT_DOUBLE_EQ(age, -0.005);
            delivered = frame.PlaneData(0);
            descriptor = frame.RawFrame();
            entered.set_value(device->releases);
            EXPECT_EQ(ready.wait_for(5s), std::future_status::ready);
            kept = std::move(frame);
        };
        return ReadWasapiPacket(*device.Get(), kStereo, consume, [&] { return device->clock; });
    });
    const auto status = releases_at_entry.wait_for(5s);
    resume.set_value();
    ASSERT_EQ(read.get(), S_OK);
    ASSERT_EQ(status, std::future_status::ready);
    EXPECT_EQ(releases_at_entry.get(), 1);
    EXPECT_EQ(device->releases, 1);
    ASSERT_TRUE(kept.IsValid());
    EXPECT_EQ(kept.RawFrame(), descriptor);
    EXPECT_EQ(kept.PlaneData(0), delivered);
    EXPECT_EQ(kept.RawFrame()->ch_layout.u.mask, AV_CH_LAYOUT_STEREO);
    EXPECT_EQ(device->samples.front(), -1);
    EXPECT_EQ(reinterpret_cast<const int16_t*>(kept.PlaneData(0))[0], 11);
    EXPECT_EQ(reinterpret_cast<const int16_t*>(kept.PlaneData(0))[3], 44);
}

TEST(WasapiPacketTest, SilentPacketNeedsNoSourcePointer) {
    auto device = Make<PacketDevice>();
    device->silent = true;
    int calls = 0;
    const HRESULT hr = ReadWasapiPacket(*device.Get(), kStereo, [&](MediaFrame packet, double) {
        const auto* frame = packet.RawFrame();
        ++calls;
        EXPECT_EQ(device->releases, 1);
        EXPECT_EQ(frame->nb_samples, 2);
        EXPECT_EQ(frame->ch_layout.nb_channels, 2);
        EXPECT_EQ(frame->format, AV_SAMPLE_FMT_S16);
        EXPECT_EQ(frame->sample_rate, 48000);
        for (int i = 0; i < 8; ++i) EXPECT_EQ(frame->data[0][i], 0);
    });
    EXPECT_EQ(hr, S_OK);
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(device->releases, 1);
}

TEST(WasapiPacketTest, EmptyOrFailedReadHasNothingToRelease) {
    for (HRESULT result : {AUDCLNT_S_BUFFER_EMPTY, AUDCLNT_E_DEVICE_INVALIDATED}) {
        auto device = Make<PacketDevice>();
        device->read_result = result;
        const auto reject = [](MediaFrame, double) { ADD_FAILURE() << "Unexpected packet"; };
        EXPECT_EQ(ReadWasapiPacket(*device.Get(), kStereo, reject), result);
        EXPECT_EQ(device->releases, 0);
    }
}

TEST(WasapiPacketTest, ReleaseFailureRejectsThePacketWithoutRetry) {
    auto device = Make<PacketDevice>();
    device->release_result = AUDCLNT_E_DEVICE_INVALIDATED;
    const auto reject = [](MediaFrame, double) { ADD_FAILURE() << "Unexpected packet"; };
    EXPECT_EQ(ReadWasapiPacket(*device.Get(), kStereo, reject), AUDCLNT_E_DEVICE_INVALIDATED);
    EXPECT_EQ(device->releases, 1);
}

TEST(WasapiPacketTest, AllocationAndCopyFailuresDropOnlyTheirOwnPackets) {
    auto device = Make<PacketDevice>();
    WasapiFormat invalid = kStereo;
    invalid.samples = AV_SAMPLE_FMT_NONE;  // av_frame_get_buffer fails deterministically.
    int calls = 0;
    const auto count = [&](MediaFrame, double) { ++calls; };
    EXPECT_EQ(ReadWasapiPacket(*device.Get(), invalid, count), S_OK);
    EXPECT_EQ(device->releases, 1);
    EXPECT_EQ(calls, 0);
    invalid = kStereo;
    invalid.block_align = 8;  // Inconsistent with the packed stereo format.
    EXPECT_EQ(ReadWasapiPacket(*device.Get(), invalid, count), S_OK);
    EXPECT_EQ(device->releases, 2);
    EXPECT_EQ(calls, 0);
    EXPECT_EQ(ReadWasapiPacket(*device.Get(), kStereo, count), S_OK);
    EXPECT_EQ(device->releases, 3);
    EXPECT_EQ(calls, 1);
}

TEST(WasapiPacketTest, AgeAtDeliveryKeepsTheFirstSampleTimeAndAllowsFutureLoopback) {
    auto check = [](UINT64 position, int64_t release_ticks, double expected_age) {
        auto device = Make<PacketDevice>();
        device->first_sample = position;
        device->release_ticks = release_ticks;
        double age = 2.0;
        const auto consume = [&](MediaFrame, double seconds) { age = seconds; };
        ASSERT_EQ(ReadWasapiPacket(*device.Get(), kStereo, consume, [&] { return device->clock; }), S_OK);
        EXPECT_DOUBLE_EQ(age, expected_age);
    };
    check(30'000'000, 20'000, 0.002);
    check(30'050'000, 0, -0.005);
    check(0, 20'000, 0.0);
    check(10'000'000, 0, 1.0);
    check(50'000'000, 0, -1.0);
}

}  // namespace
}  // namespace mvp::capture::win

#endif  // _WIN32
