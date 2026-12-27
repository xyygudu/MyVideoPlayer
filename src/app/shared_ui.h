#ifndef MVP_APP_SHARED_UI_H_
#define MVP_APP_SHARED_UI_H_

#include <QColor>
#include <QIcon>
#include <QString>

#include "app_theme.h"

class QLabel;
class QWidget;

/// Helpers shared by the pages: SVG icons, section headers, the form style
/// sheet, value formatting and capture exclusion.
namespace shared_ui {

/// Loads an SVG resource, with `color` in place of its `currentColor` (see
/// docs/icon-design-standard.md). The icon is drawn as vectors, so it is
/// sharp at any size and display scaling.
QIcon LoadSvgIcon(const QString& resource_path, const QColor& color = ui_theme::kTextPrimary);

/// Section title, styled by FormStyleSheet().
QLabel* MakeSectionHeader(const QString& text, QWidget* parent);

/// Style sheet of the form pages and side panels: inputs, combo and spin
/// boxes, sliders and progress bars, plus these object names. Buttons: the
/// main action "PrimaryButton" (red with the property danger=true), others
/// "SecondaryButton", text only "LinkButton". Labels: "SectionHeader",
/// "StatusHeadline", "RowTitle", "RowNote" and "KeyCap".
QString FormStyleSheet();

/// Makes the combo boxes, sliders and spin boxes under `root` ignore the
/// mouse wheel unless they have the focus, so scrolling a long form scrolls
/// it instead of changing whatever value passes under the cursor.
void GuardWheel(QWidget* root);

/// "01:02:03".
QString FormatDuration(double seconds);

/// "12.3 MB".
QString FormatBytes(qint64 bytes);

/// Opens the file manager with `path` selected.
void RevealInFolder(const QString& path);

/// Keeps a top-level window out of screen captures (Windows 10 2004+), so
/// the recorder's own overlays never appear in a recording.
void ExcludeFromCapture(QWidget* window);

/// Toggles full-window mouse click-through in place without recreating the
/// native window handle on Windows (preserving WDA_EXCLUDEFROMCAPTURE and
/// avoiding visual flicker).
void SetClickThrough(QWidget* window, bool transparent);

}  // namespace shared_ui

#endif  // MVP_APP_SHARED_UI_H_
