#ifndef MVP_APP_APP_THEME_H_
#define MVP_APP_APP_THEME_H_

#include <QColor>

/// Centralized visual design tokens (see openspec/changes/product-ui-shell/
/// design.md "Visual Design Spec"). Every color/size used by the custom
/// shell widgets SHOULD come from here instead of being a magic number
/// scattered across widget .cc files.
namespace ui_theme {

// --- Palette (light theme) ---
inline const QColor kBgNav{"#F5F6F8"};
inline const QColor kBgContent{"#FFFFFF"};
inline const QColor kAccent{"#4F7CFF"};
inline const QColor kAccentSoft{"#EAF0FF"};
inline const QColor kAccentDisabled{"#C7D3F5"};
inline const QColor kHoverTint{"#EFEFF2"};
inline const QColor kTextPrimary{"#1F2329"};
inline const QColor kTextSecondary{"#767C88"};
inline const QColor kBorder{"#E5E6EB"};
inline const QColor kSwitchOff{"#C2C7D0"};
inline const QColor kCloseHover{"#E81123"};
inline const QColor kSuccess{"#30A46C"};
inline const QColor kWarning{"#F5A623"};
inline const QColor kDanger{"#E5484D"};

// --- Window ---
inline constexpr int kDefaultWindowWidth = 1200;
inline constexpr int kDefaultWindowHeight = 720;
inline constexpr int kResizeMargin = 6;  // px hit-test margin for edge/corner drag-resize

// --- Icons (see docs/icon-design-standard.md) ---
// The drawing fills 5/6 of the box, so this looks as tall as 13-15 px text.
inline constexpr int kIconSize = 20;

// --- Title bar ---
inline constexpr int kTitleBarHeight = 40;
inline constexpr int kAvatarSize = 24;
inline constexpr int kWindowButtonWidth = 40;

// --- Navigation bar ---
inline constexpr int kNavWidth = 200;
inline constexpr int kLogoAreaHeight = 72;
inline constexpr int kLogoIconSize = 38;
inline constexpr int kNavItemHeight = 48;
inline constexpr int kNavSelectedBarWidth = 3;
inline constexpr int kNavItemLeftPadding = 12;
inline constexpr int kNavIconSize = 20;
inline constexpr int kNavIconTextGap = 8;

// --- Content / cards ---
inline constexpr int kContentPadding = 24;
inline constexpr int kCardWidth = 280;
inline constexpr int kCardHeight = 240;
inline constexpr int kCardThumbnailHeight = 140;
inline constexpr int kCardCornerRadius = 8;
inline constexpr int kCardPadding = 16;       // inside Card rows

// --- Form pages (see form_layout.h) ---
inline constexpr int kFormColumnMaxWidth = 720;
inline constexpr int kFormSectionSpacing = 24;
inline constexpr int kFormHeadWidth = 84;     // labels, and the toggles in their place
inline constexpr int kFormColumnSpacing = 12;
inline constexpr int kFormRowSpacing = 10;

}  // namespace ui_theme

#endif  // MVP_APP_APP_THEME_H_
