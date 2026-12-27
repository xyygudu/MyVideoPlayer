# app-icons Specification

## Purpose
Defines the application's icon set and logo: one shared drawing grid, how the
icons are loaded and sized, and where they appear. The drawing rules are in
docs/icon-design-standard.md.

## Requirements
### Requirement: Icon resource compilation
A `.qrc` resource file SHALL compile all SVG icons from `src/app/resources/icons/` into the application binary, making them accessible via `:/icons/<filename>.svg` resource paths. The `Qt6::Svg` module SHALL be linked to enable SVG rendering.

#### Scenario: SVG icon loads from resource
- **WHEN** the app calls `shared_ui::LoadSvgIcon(":/icons/home.svg")`
- **THEN** the icon renders correctly without file-not-found errors or runtime SVG parsing failures

### Requirement: One drawing grid
Every functional icon SHALL be drawn on a 24×24 grid with a 2-unit round pen and corner radius 3, staying within 2..22 including the stroke, so that icons of the same size look equally large and heavy. Icons SHALL use `currentColor`; only the `spin_*` arrows for style sheets have fixed colors and a cropped view box.

#### Scenario: Live area
- **WHEN** any functional icon is rendered at 240×240
- **THEN** the outer 1/12 on each side stays transparent

### Requirement: Icons are drawn as vectors at the requested size
`shared_ui::LoadSvgIcon` SHALL return an icon that draws the SVG at the target's physical resolution instead of scaling a pixmap, fades it when disabled, and leaves the area around the drawing transparent. `IconButton` SHALL draw its icon exactly `icon_size` logical pixels large, independent of the button's size.

#### Scenario: Display scaling
- **WHEN** the display scaling is 150%
- **THEN** icons are as sharp as the text next to them

#### Scenario: Icon next to text
- **WHEN** a 20px icon stands next to 13–15px text, e.g. the folder button beside a path
- **THEN** the drawing is about as tall as the text

### Requirement: Nav bar icon assignment
Navigation items SHALL be constructed with their icon: "主页" `home.svg`, "播放器" `player.svg`, "转码器" `converter.svg`, "录屏" `recorder.svg`, "设置" `settings.svg`. Icons are `kNavIconSize` (20px) large and take the accent color together with the text while selected.

#### Scenario: Selected item
- **WHEN** a nav item becomes selected
- **THEN** both its icon and its text turn `kAccent`

### Requirement: Application logo
`app_logo.svg` SHALL be a white toolbox with a play sign on a blue gradient tile. It SHALL appear at the top left of the navigation bar (`kLogoIconSize`, 38px) and as the window and taskbar icon.

#### Scenario: Logo in the navigation bar
- **WHEN** the app starts
- **THEN** the logo is shown left of "音视频工具箱", aligned with the navigation icons below it
