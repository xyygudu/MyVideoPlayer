#ifndef MVP_CAPTURE_WIN_DESKTOP_COMPOSE_H_
#define MVP_CAPTURE_WIN_DESKTOP_COMPOSE_H_

#include <cstdint>

namespace mvp::capture::win {

/// The constants of gpu/shaders/desktop_compose_ps.hlsl; the defaults show the
/// picture at the top-left of the frame and nothing else.
struct ComposeConstants {
    int32_t cursor_origin[2]{};
    int32_t cursor_size[2]{};
    int32_t halo_center[2]{};
    float halo_radius{0.0f};
    float halo_alpha{0.0f};
    float halo_color[3]{};
    float sdr_white{0.0f};
    float picture_origin[2]{};
    float picture_size[2]{};
    float picture_scale{1.0f};
    float highlight_peak{0.0f};
    float padding[2]{};
};
static_assert(sizeof(ComposeConstants) == 80, "cbuffer layout");

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_DESKTOP_COMPOSE_H_