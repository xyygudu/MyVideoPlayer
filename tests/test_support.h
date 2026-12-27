#ifndef MVP_TESTS_TEST_SUPPORT_H_
#define MVP_TESTS_TEST_SUPPORT_H_

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "mvp/media_player.h"

namespace mvp::test {

/// Absolute path of a clip made by generate_test_media.cmake.
std::string MediaPath(const std::string& name);

/// A fresh output path under the build tree (any old file is removed).
std::string ScratchPath(const std::string& name);

/// The environment variable's value; empty when it is not set.
std::string GetEnv(const char* name);

/// Polls `done` every 10 ms, pumping this thread's window messages, until it
/// returns true or `timeout` passes. Returns the last result.
bool WaitUntil(const std::function<bool()>& done, std::chrono::milliseconds timeout);

/// Pumps this thread's window messages for `duration`.
void PumpFor(std::chrono::milliseconds duration);

/// Average of R, G and B over the whole frame; -1 for an empty frame.
double MeanLuma(const CapturedFrame& frame);

/// Mean absolute RGB difference; 255 when the sizes differ.
double MeanAbsDiff(const CapturedFrame& a, const CapturedFrame& b);

/// The frame mirrored left to right.
CapturedFrame Mirrored(const CapturedFrame& frame);

/// Writes the frame as a binary PPM, to inspect a failure.
void SaveImage(const CapturedFrame& frame, const std::string& path);

/// A native window that is never shown: the renderer needs a real HWND.
class HiddenWindow {
  public:
    HiddenWindow(int width, int height);
    ~HiddenWindow();

    HiddenWindow(const HiddenWindow&) = delete;
    HiddenWindow& operator=(const HiddenWindow&) = delete;

    void* handle() const { return hwnd_; }

  private:
    void* hwnd_{nullptr};
};

/// A borderless topmost window filled with one color, for tests that record
/// the screen. Placed in physical pixels; it does not take the focus.
class SolidColorWindow {
  public:
    SolidColorWindow(int x, int y, int width, int height, uint32_t rgb);
    ~SolidColorWindow();

    SolidColorWindow(const SolidColorWindow&) = delete;
    SolidColorWindow& operator=(const SolidColorWindow&) = delete;

    /// WindowInfo::id of this window.
    uint64_t id() const { return reinterpret_cast<uint64_t>(hwnd_); }
    void MoveTo(int x, int y);
    void Resize(int width, int height);
    void Minimize();
    void SetColor(uint32_t rgb);

  private:
    void Fill();

    void* hwnd_{nullptr};
    void* brush_{nullptr};
};

/// A borderless topmost window showing gray vertical bands of equal width with
/// the given linear brightness, 1.0 being 80 nits: HDR content on a display in
/// HDR mode.
class HdrBandsWindow {
  public:
    HdrBandsWindow(int x, int y, int width, int height, const std::vector<float>& bands);
    ~HdrBandsWindow();

    HdrBandsWindow(const HdrBandsWindow&) = delete;
    HdrBandsWindow& operator=(const HdrBandsWindow&) = delete;

    /// WindowInfo::id of this window; 0 when it could not be drawn.
    uint64_t id() const { return drawn_ ? reinterpret_cast<uint64_t>(hwnd_) : 0; }

  private:
    bool Draw(int width, int height, const std::vector<float>& bands);

    void* hwnd_{nullptr};
    bool drawn_{false};
};

}  // namespace mvp::test

#endif  // MVP_TESTS_TEST_SUPPORT_H_
