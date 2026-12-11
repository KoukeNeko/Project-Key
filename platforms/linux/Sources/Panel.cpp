#include "Panel.h"

#include <dbus_public.h>
#include <fcitx-utils/dbus/matchrule.h>
#include <fcitx/addonmanager.h>
#include <fcitx/instance.h>
#include <gio/gio.h>
#include <pango/pangocairo.h>

#include <sys/mman.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>

#include "PanelMetrics.h"

namespace ProjectKey {

namespace {

using namespace Metrics;
using namespace Metrics::Colors;

// Windows' corners, fonts and sizes (platforms/windows/Sources/Common/Layout.h).
constexpr float kPillRadius = 4;
constexpr float kProofSize = 14, kCandidateSize = 19, kLabelSize = 12, kPageSize = 11, kKeySize = 11, kBadgeSize = 15;
constexpr char kTextFont[] = "Noto Sans CJK TC";
constexpr char kMonoFont[] = "Noto Sans Mono, DejaVu Sans Mono, monospace";
constexpr char kKeyFont[] = "Noto Sans, sans-serif";
constexpr char kReplacedArrow[] = " → ";
// The background's opacity over a blur. Thicker than over Acrylic (0.6):
// KWin's blur adds no tint of its own, so over a white page 0.6 dark reads as light gray.
constexpr float kAcrylicTint = 0.85f;

// The colors on the dark or the light fill; the accent and danger are the same on both, and the
// soft accent is the theme's (Panel::theme_).
struct Palette {
  uint32_t background, line, text, muted;
  float lip, edge;  // black at these alphas: the keycap's lip, and the badge's edge
};
constexpr Palette kDarkPalette{kBackground, kLine, kText, kMuted, 0.35f, 0.5f};
constexpr Palette kLightPalette{Light::kBackground, Light::kLine, Light::kText, Light::kMuted, 0.15f, 0.12f};

const Palette& PaletteOf(bool light) {
  return light ? kLightPalette : kDarkPalette;
}

// The desktop portal's settings, where KDE, GNOME and others say whether apps should be light or dark.
constexpr char kPortal[] = "org.freedesktop.portal.Desktop", kPortalPath[] = "/org/freedesktop/portal/desktop";
constexpr char kPortalSettings[] = "org.freedesktop.portal.Settings", kAppearanceNamespace[] = "org.freedesktop.appearance";
constexpr uint64_t kPortalTimeoutUs = 5'000'000;  // the portal may start on the first call, at login

// The setting of the given signature at the message's read position, in `variants` variants: one
// in the signal, two from Read. (Message::peekType cannot tell: on a plain value it throws.)
template <typename T>
std::optional<T> PortalValue(fcitx::dbus::Message& message, int variants, const char* signature) {
  using fcitx::dbus::Container;
  for (int i = 1; i < variants; i++) message >> Container(Container::Type::Variant, fcitx::dbus::Signature("v"));
  T value{};
  message >> Container(Container::Type::Variant, fcitx::dbus::Signature(signature)) >> value;
  return message ? std::optional<T>(value) : std::nullopt;
}

std::optional<uint32_t> ColorScheme(fcitx::dbus::Message& message, int variants) {
  return PortalValue<uint32_t>(message, variants, "u");
}

// The accent-color, red, green and blue from 0 to 1 (GNOME 47 and KDE give one); a value outside
// that range means none, as the portal's documentation says.
std::optional<uint32_t> AccentColor(fcitx::dbus::Message& message, int variants) {
  auto rgb = PortalValue<fcitx::dbus::DBusStruct<double, double, double>>(message, variants, "(ddd)");
  if (!rgb) return std::nullopt;
  auto [red, green, blue] = rgb->data();
  uint32_t color = 0;
  for (double c : {red, green, blue}) {
    if (!(c >= 0 && c <= 1)) return kNoColor;
    color = color << 8 | static_cast<uint32_t>(std::lround(c * 255));
  }
  return color;
}

// GNOME's interface settings where its schema has `key`, else null.
GSettings* GnomeInterface(const char* key) {
  GSettingsSchemaSource* source = g_settings_schema_source_get_default();
  GSettingsSchema* schema = source ? g_settings_schema_source_lookup(source, "org.gnome.desktop.interface", TRUE) : nullptr;
  bool found = schema && g_settings_schema_has_key(schema, key);
  if (schema) g_settings_schema_unref(schema);
  return found ? g_settings_new("org.gnome.desktop.interface") : nullptr;
}

// GNOME's own setting, for a GNOME without the portal: true unless it prefers dark, false
// elsewhere. Nothing here runs GLib's main loop to hear it change, so it is read at each showing.
bool GnomePrefersLight() {
  static GSettings* settings = GnomeInterface("color-scheme");
  if (!settings) return false;
  gchar* scheme = g_settings_get_string(settings, "color-scheme");
  bool light = g_strcmp0(scheme, "prefer-dark") != 0;
  g_free(scheme);
  return light;
}

// GNOME's Reduce Animation (enable-animations off): the windows then show and move without
// slides or fades, as they do for Windows' and macOS's reduce motion. Read at each use, as above.
bool ReducesMotion() {
  static GSettings* settings = GnomeInterface("enable-animations");
  return settings && !g_settings_get_boolean(settings, "enable-animations");
}

constexpr uint64_t kFrameUs = 8000;

uint64_t NowMs() {
  return fcitx::now(CLOCK_MONOTONIC) / 1000;
}

float Ease(float t) {
  return 1 - std::pow(1 - t, 3.f);
}

// Replaces the window with the group popped to the source, at an opacity.
void PaintGroup(cairo_t* cr, float alpha) {
  if (alpha >= 1) {
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    return;
  }
  // SOURCE with an alpha would keep part of the last frame, which is the last showing's.
  cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  cairo_paint_with_alpha(cr, alpha);
}

void SetColor(cairo_t* cr, uint32_t rgb, float alpha = 1) {
  cairo_set_source_rgba(cr, ((rgb >> 16) & 0xff) / 255.0, ((rgb >> 8) & 0xff) / 255.0, (rgb & 0xff) / 255.0, alpha);
}

void RoundedRect(cairo_t* cr, double left, double top, double right, double bottom, double radius) {
  radius = std::min({radius, (right - left) / 2, (bottom - top) / 2});
  cairo_new_sub_path(cr);
  cairo_arc(cr, right - radius, top + radius, radius, -M_PI / 2, 0);
  cairo_arc(cr, right - radius, bottom - radius, radius, 0, M_PI / 2);
  cairo_arc(cr, left + radius, bottom - radius, radius, M_PI / 2, M_PI);
  cairo_arc(cr, left + radius, top + radius, radius, M_PI, 3 * M_PI / 2);
  cairo_close_path(cr);
}

// A window's background with a 1px edge, rounded where a compositor shows the
// corners; over a blur, a tint of it, as over Acrylic on Windows.
void DrawBackground(cairo_t* cr, float width, float height, bool rounded, bool blurred, bool light) {
  const Palette& colors = PaletteOf(light);
  RoundedRect(cr, 0.5, 0.5, width - 0.5, height - 0.5, rounded ? kWindowRadius : 0);
  SetColor(cr, colors.background, blurred ? kAcrylicTint : 1);
  cairo_fill_preserve(cr);
  SetColor(cr, colors.line, blurred ? 0.6f : 1);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
}

// One line of text laid out with a font, and where to draw it.
struct Line {
  PangoLayout* layout = nullptr;
  float width = 0, height = 0, baseline = 0;
  explicit Line(PangoLayout* l) : layout(l) {
    PangoRectangle logical;
    pango_layout_get_extents(layout, nullptr, &logical);
    width = std::ceil(static_cast<float>(logical.width) / PANGO_SCALE);
    height = static_cast<float>(logical.height) / PANGO_SCALE;
    baseline = static_cast<float>(pango_layout_get_baseline(layout)) / PANGO_SCALE;
  }
  ~Line() { g_object_unref(layout); }
  Line(const Line&) = delete;
  Line& operator=(const Line&) = delete;
  void draw(cairo_t* cr, float x, float y) const {
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
  }
  // Centered vertically in a line box starting at `top`.
  void draw(cairo_t* cr, float x, float top, float lineHeight) const { draw(cr, x, top + (lineHeight - height) / 2); }
};

// FreeType and HarfBuzz map the fonts' files, and measuring and drawing the candidates of key after key
// reads pages all over them, 30 MB with the CJK and emoji fonts: they go back each time the window is
// shown (10 MB less while a sentence is composed) and when it is gone. They stay in the system's file cache.
// shortcut: reads /proc/self/maps at every key, 0.5 ms of it; remember the fonts' mappings if that shows.
void ReleaseFontPages() {
  std::ifstream maps("/proc/self/maps");
  for (std::string line; std::getline(maps, line);) {
    unsigned long long start = 0, end = 0;
    char permissions[5] = "";
    // Read-only mappings alone ("r--p"): nothing written is in them to lose.
    if (std::sscanf(line.c_str(), "%llx-%llx %4s", &start, &end, permissions) != 3 || permissions[1] != '-') continue;
    std::string_view path(line);
    for (std::string_view type : {".ttc", ".ttf", ".otf", ".otc"}) {
      if (path.ends_with(type)) madvise(reinterpret_cast<void*>(start), end - start, MADV_DONTNEED);
    }
  }
}

PangoFontDescription* Font(const char* family, float size, PangoWeight weight) {
  PangoFontDescription* font = pango_font_description_from_string(family);
  pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
  pango_font_description_set_weight(font, weight);
  return font;
}

}  // namespace

Panel::Panel(fcitx::Instance* instance, const Settings& settings) : settings_(settings), loop_(instance->eventLoop()) {
  // X windows cannot be placed at a Wayland app's caret; input method popups can, and on
  // GNOME, which has none, its shell can. An X11 app under XWayland has its caret on the X
  // screen, where popups cannot go, so X windows serve it there too.
  const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
  bool gnome = desktop && std::string_view(desktop).find("GNOME") != std::string_view::npos;
  if (!std::getenv("WAYLAND_DISPLAY")) {
    screens_.push_back(OpenX11Screen(loop_));
  } else {
    screens_.push_back(gnome ? OpenGnomeScreen(instance) : OpenWaylandScreen(instance));
    if (!gnome && std::getenv("DISPLAY")) screens_.push_back(OpenX11Screen(loop_));
  }
  std::erase(screens_, nullptr);
  if (screens_.empty()) return;
  screen_ = screens_.front().get();
  scale_ = screen_->scale();

  context_ = pango_font_map_create_context(pango_cairo_font_map_get_default());
  proofFont_ = Font(kTextFont, kProofSize, PANGO_WEIGHT_NORMAL);
  candidateFont_ = Font(kTextFont, kCandidateSize, PANGO_WEIGHT_NORMAL);
  labelFont_ = Font(kMonoFont, kLabelSize, PANGO_WEIGHT_MEDIUM);
  pageFont_ = Font(kMonoFont, kPageSize, PANGO_WEIGHT_MEDIUM);
  keyFont_ = Font(kKeyFont, kKeySize, PANGO_WEIGHT_MEDIUM);
  badgeFont_ = Font(kTextFont, kBadgeSize, PANGO_WEIGHT_MEDIUM);
  // Every column fits a two-character word.
  columnWidth_ = kCellSide + width("6", labelFont_) + kLabelGap + width("國國", candidateFont_) + kCellSide;
  watchAppearance(instance);
}

Panel::~Panel() {
  panelTimer_.reset();
  badgeTimer_.reset();
  panel_.reset();
  hint_.reset();
  proof_.reset();
  badge_.reset();
  for (PangoFontDescription* font : {proofFont_, candidateFont_, labelFont_, pageFont_, keyFont_, badgeFont_}) {
    if (font) pango_font_description_free(font);
  }
  if (context_) g_object_unref(context_);
}

PangoLayout* Panel::layout(const std::string& text, PangoFontDescription* font) const {
  PangoLayout* layout = pango_layout_new(context_);
  pango_layout_set_font_description(layout, font);
  pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
  return layout;
}

float Panel::width(const std::string& text, PangoFontDescription* font) const {
  return text.empty() ? 0 : Line(layout(text, font)).width;
}

std::vector<std::string> Panel::problems() const {
  std::vector<std::string> problems;
  if (!screen_) {
    problems.push_back("連不上 X11 或 Wayland 顯示，候選字窗改用 Fcitx5 的面板");
  } else if (std::string problem = screens_.front()->problem(); !problem.empty()) {
    problems.push_back(problem);
  }
  // The other fonts fall back to a generic family; this one has no stand-in.
  PangoFontFamily** families = nullptr;
  int count = 0;
  pango_font_map_list_families(pango_cairo_font_map_get_default(), &families, &count);
  bool found = std::any_of(families, families + count,
                           [](PangoFontFamily* family) { return g_ascii_strcasecmp(pango_font_family_get_name(family), kTextFont) == 0; });
  g_free(families);
  if (!found) problems.push_back(std::string("缺少 ") + kTextFont + " 字型（Debian／Ubuntu 的 fonts-noto-cjk），候選字會用別的字型");
  return problems;
}

// A cell's natural width: side padding, label, gap, text, side padding.
float Panel::cellWidth(const std::string& candidate) const {
  return kCellSide + width("6", labelFont_) + kLabelGap + width(candidate, candidateFont_) + kCellSide;
}

int Panel::span(const std::string& candidate) const {
  int span = static_cast<int>(std::ceil((cellWidth(candidate) + kCellGap) / (columnWidth_ + kCellGap)));
  return std::clamp(span, 1, kMaxGridColumns);
}

// MARK: Windows

Screen* Panel::screenFor(const fcitx::InputContext& ic) const {
  for (const auto& screen : screens_) {
    if (screen->reaches(ic)) return screen.get();
  }
  return nullptr;
}

void Panel::use(const fcitx::InputContext& ic) {
  Screen* screen = screenFor(ic);
  if (!screen || screen == screen_) return;
  if (panel_) finishHide();
  unmapBadge();  // dictation shows again on the new screen
  panelTimer_.reset();
  badgeTimer_.reset();
  panel_.reset();
  hint_.reset();
  proof_.reset();
  badge_.reset();
  owner_ = nullptr;
  screen_ = screen;
}

bool Panel::blurs() {
  return settings_.get(Setting::kAppearance) == 1 && screen_->blurs();
}

// No preference (0) is light: GNOME's default style says so, and libadwaita draws it light.
bool Panel::light() const {
  int appearance = settings_.get(Setting::kAppearance);
  if (appearance == 0 || appearance == 2) return appearance == 2;
  return colorScheme_ ? *colorScheme_ != 1 : GnomePrefersLight();
}

// Asks the portal once, without waiting, and follows its changes.
void Panel::watchAppearance(fcitx::Instance* instance) {
  fcitx::AddonInstance* dbus = instance->addonManager().addon("dbus");
  fcitx::dbus::Bus* bus = dbus ? dbus->call<fcitx::IDBusModule::bus>() : nullptr;
  if (!bus) return;
  appearanceChanged_ = bus->addMatch(
      fcitx::dbus::MatchRule(kPortal, kPortalPath, kPortalSettings, "SettingChanged", {kAppearanceNamespace}),
      [this](fcitx::dbus::Message& message) {
        std::string ns, key;
        message >> ns >> key;
        if (ns != kAppearanceNamespace) return true;
        if (key == "color-scheme") {
          if (std::optional<uint32_t> scheme = ColorScheme(message, 1)) colorScheme_ = scheme;
        } else if (key == "accent-color") {
          if (std::optional<uint32_t> accent = AccentColor(message, 1)) accentColor_ = accent;
        }
        return true;
      });
  fcitx::dbus::Message call = bus->createMethodCall(kPortal, kPortalPath, kPortalSettings, "Read");
  call << std::string(kAppearanceNamespace) << std::string("color-scheme");
  colorSchemeRead_ = call.callAsync(kPortalTimeoutUs, [this](fcitx::dbus::Message& reply) {
    if (!reply.isError() && !colorScheme_) colorScheme_ = ColorScheme(reply, 2);  // a change may have come first
    return true;
  });
  call = bus->createMethodCall(kPortal, kPortalPath, kPortalSettings, "Read");
  call << std::string(kAppearanceNamespace) << std::string("accent-color");
  accentColorRead_ = call.callAsync(kPortalTimeoutUs, [this](fcitx::dbus::Message& reply) {
    if (!reply.isError() && !accentColor_) accentColor_ = AccentColor(reply, 2);
    return true;
  });
}

// Over a blur the text sits on a translucent window, where subpixel
// antialiasing would fringe; Windows draws it grayscale there too.
void Panel::setFontOptions(bool blurred) {
  cairo_font_options_t* options = cairo_font_options_create();
  if (blurred) cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
  pango_cairo_context_set_font_options(context_, options);
  cairo_font_options_destroy(options);
}

// A repeating frame timer. It is never destroyed while it may be running its
// callback: a finished animation just lets the one-shot lapse.
void Panel::startTimer(std::unique_ptr<fcitx::EventSourceTime>& timer, bool (Panel::*tick)()) {
  uint64_t next = fcitx::now(CLOCK_MONOTONIC) + kFrameUs;
  // Fcitx5 5.0 (Ubuntu 22.04) throws once its loop has ended, as it takes the focus from each field
  // while exiting: no animation then, rather than aborting Fcitx5 on its way out.
  try {
    if (timer) {
      timer->setTime(next);
      timer->setOneShot();
      return;
    }
    // An accuracy of 0 means sd-event's default, 250ms, which would coalesce the frames.
    timer = loop_.addTimeEvent(CLOCK_MONOTONIC, next, 1000, [this, tick](fcitx::EventSourceTime* source, uint64_t) {
      if ((this->*tick)()) {
        source->setNextInterval(kFrameUs);
        source->setOneShot();
      }
      return true;
    });
  } catch (const fcitx::EventLoopException&) {
  }
}

// MARK: Candidate window

// Marks sit in the bottom pad; the letters typed (PanelContent::spelling) take a line over the sentence.
static float ProofRowHeight(const PanelContent& c) {
  return kProofPad + kProofLine * (c.spelling.empty() ? 1 : 2) + kProofPad;
}

PanelContent Panel::givenContent() const {
  return proofContent_ ? *proofContent_ : *content_;
}

float Panel::proofHeight() const {
  return content_ && content_->showsProof ? ProofRowHeight(*content_) : 0;
}

float Panel::rowHeight() const {
  return content_ ? RowsHeight(cells_, content_->vertical && !content_->pageLabel.empty()) : 0;
}

float Panel::rowTop() const {
  bool both = content_->showsProof && !content_->rows.empty();
  return proofBelow_ ? 0 : proofHeight() + (both ? 1 : 0);
}

float Panel::keyWidth(const PanelContent& c) const {
  return std::max(kKeyHeight, width(c.keyHint, keyFont_) + 2 * kKeyPadding);
}

float Panel::proofWidth(const PanelContent& c) const {
  std::string sentence;
  for (const std::string& segment : c.segments) sentence += segment;
  sentence += c.pendingReading;
  float key = c.keyHint.empty() ? 0 : kKeyGap + keyWidth(c);
  if (!c.replacedText.empty()) key += width(c.replacedText + kReplacedArrow, proofFont_);
  return kProofLeft + std::max(width(sentence, proofFont_) + key, width(c.spelling, proofFont_)) + kProofRight;
}

float Panel::fittingWidth() const {
  float result = content_->showsProof ? proofWidth(*content_) : 0;
  if (content_->rows.empty()) return result;
  // The same from typing to choosing: a row is as wide as its cells, and a page label and chevron follow;
  // 直式's page label is under the column.
  bool tail = !content_->pageLabel.empty() && !content_->vertical;
  return std::max(result, cellsRight() + (tail ? tailWidth() : kRowLeft));
}

float Panel::cellsRight() const {
  return CellsRight(cells_, !content_->pageLabel.empty(), content_->gridAligned, columnWidth_, content_->columns);
}

// The first row's end: with more rows, the page label and a chevron, down while folded and
// up while unfolded. Width reserves the widest label for the current page count (e.g. 99/99
// for two-digit totals), so the tail does not change as the page does.
float Panel::tailWidth() const {
  return kPageLeft + width(ReservedPageLabel(content_->pageLabel), pageFont_) + kChevronGap + kChevronWidth + kChevronInset;
}

Panel::Rect Panel::selectionRect() const {
  if (!content_) return {};
  const auto& rows = content_->rows;
  // While typing (selectedRow -1), the one row, drawn as when choosing though its digits type
  // Zhuyin, so choosing from it changes nothing on screen.
  int labeledRow = std::max(0, content_->selectedRow);
  if (labeledRow >= static_cast<int>(rows.size())) return {};
  const auto& row = rows[labeledRow];
  if (content_->selection < 0 || content_->selection >= static_cast<int>(row.size())) return {};
  float cellHeight = kCellTop + kCellLine + kCellBottom;
  CellBox box = cells_[labeledRow][content_->selection];
  float top = kRowTop + labeledRow * (cellHeight + kCellGap) + box.top;
  return {box.left, top, box.left + box.width, top + cellHeight};
}

float Panel::shownRowTop() const {
  return oldRowTop_ + (rowTop() - oldRowTop_) * progress_;
}

// Whether the proof row fades between two places rather than staying where it is.
bool Panel::proofMoves() const {
  return oldContent_ && (oldContent_->showsProof != content_->showsProof || oldProofBelow_ != proofBelow_);
}

Panel::Rect Panel::shownSelectionRect() const {
  if (!sliding_) return pillTo_;
  float t = Ease(std::min(1.f, static_cast<float>(NowMs() - slideStart_) / kSlideMs));
  auto mix = [t](float a, float b) { return a + (b - a) * t; };
  return {mix(pillFrom_.left, pillTo_.left), mix(pillFrom_.top, pillTo_.top), mix(pillFrom_.right, pillTo_.right),
          mix(pillFrom_.bottom, pillTo_.bottom)};
}

void Panel::show(fcitx::InputContext& ic, const PanelContent& content, const fcitx::Rect& anchor) {
  if (!ok()) return;
  use(ic);
  scale_ = screen_->scale();  // GNOME's extension reports it after Project Key loads
  light_ = light();
  theme_ = ThemeOf(settings_.get(Setting::kThemeColor), accentColor_.value_or(kNoColor), settings_.get(Setting::kCustomThemeColor));
  if (!panel_) {
    // On Wayland the compositor can move the window above the text once it sees its size.
    panel_ = screen_->createWindow([this] { paintPanel(); },
                                   [this] {
                                     if (owner_ && content_ && panel_->mapped) show(*owner_, givenContent(), anchor_);
                                   });
    panel_->clicked = [this](int x, int y) { clickPanel(x, y); };
    panel_->moved = [this](int x, int y) { hoverPanel(x, y); };
    panel_->scrolled = [this](int notches) {
      if (scrolled && owner_ && content_ && !panelFade_.hiding()) scrolled(*owner_, notches);
    };
  }
  bool wasVisible = panel_->mapped && !panelFade_.hiding();
  // One window changing shape: it moves and resizes to the new content, across the text when it
  // changes sides, while the highlight slides, the rows move with it and the proof row fades
  // between its places.
  bool animate = wasVisible && content_ && !ReducesMotion();
  Rect from = shownSelectionRect();
  Frame frameFrom = panel_->frame;
  std::optional<PanelContent> old = content_;
  bool oldProofBelow = proofBelow_;
  float oldRowTop = content_ ? shownRowTop() : 0;
  owner_ = &ic;
  anchor_ = anchor;
  // 直式 with candidates: the proof row goes in a window of its own next to the text, the column beyond it.
  bool split = content.vertical && content.showsProof && !content.rows.empty();
  content_ = content;
  if (split) content_->showsProof = false;
  // Measured once here, not on each pointer move: Pango lays out every candidate.
  cells_.clear();
  for (const auto& row : content_->rows) {
    std::vector<int> spans;
    std::vector<float> naturalWidths;
    for (const std::string& word : row) {
      spans.push_back(span(word));
      naturalWidths.push_back(cellWidth(word));
    }
    float pageLine = content_->pageLabel.empty() ? 0 : PageLineWidth(width(ReservedPageLabel(content_->pageLabel), pageFont_));
    cells_.push_back(content_->vertical ? ColumnCells(naturalWidths, pageLine) : RowCells(spans, naturalWidths, columnWidth_, content_->gridAligned));
  }
  hover_ = {};  // the rows may have moved under a pointer that has not
  if (!wasVisible) {
    rounded_ = screen_->composited();
    panel_->setBlur(blurs());
    startFade(panelFade_, 1);
  }

  float separator = content_->showsProof && !content_->rows.empty() ? 1.f : 0.f;
  int width = static_cast<int>(std::ceil(fittingWidth() * scale_));
  int height = static_cast<int>(std::ceil((proofHeight() + separator + rowHeight()) * scale_));
  int gap = static_cast<int>(std::lround(kGapToText * scale_));
  fcitx::Rect caret = screen_->caret(ic, anchor);
  int left = caret.left() - static_cast<int>(std::lround(kAnchorInset * scale_));
  int proofWindowHeight = split ? static_cast<int>(std::ceil(ProofRowHeight(content) * scale_)) : 0;
  int proofRoom = split ? proofWindowHeight + static_cast<int>(std::lround(kProofWindowGap * scale_)) : 0;
  int top = caret.bottom() + gap + proofRoom;
  // A Tab hint goes under the window too, so it needs the room as well.
  int hintRoom = hintContent_ ? hintHeight() + static_cast<int>(std::lround(kHintGap * scale_)) : 0;
  // shortcut: on Wayland the compositor turns each popup by its own height, so the proof window
  // could open across the text from the column; place both from one popup if that shows.
  proofBelow_ = panel_->above() || top + height + hintRoom > screen_->height();
  if (proofBelow_) top = caret.top() - gap - proofRoom - height;
  left = std::max(0, std::min(left, screen_->width() - width));

  Rect to = selectionRect();
  sliding_ = animate && !from.empty() && !to.empty() && !(from == to);
  if (sliding_) {
    pillFrom_ = from;
    slideStart_ = NowMs();
  }
  pillTo_ = to;

  Frame target{left, top, width, height};
  if (animate && oldProofBelow != proofBelow_ && screen_->compositorPlaces()) {
    // On Wayland the compositor has already moved the popup across the caret; interpolating y
    // through 0 would drop the gap, shrink the surface, and bounce the compositor back.
    frameFrom.y = proofBelow_ ? caret.top() - gap - proofRoom - frameFrom.height : caret.bottom() + gap + proofRoom;
    panel_->place(frameFrom);
  }
  bool moved = frameFrom.x != left || frameFrom.y != top || frameFrom.width != width || frameFrom.height != height;
  resizing_ = animate && (moved || oldRowTop != rowTop() || old->showsProof != content_->showsProof || oldProofBelow != proofBelow_);
  if (resizing_) {
    frameFrom_ = frameFrom;
    frameTo_ = target;
    resizeStart_ = NowMs();
    oldContent_ = std::move(old);
    oldProofBelow_ = oldProofBelow;
    oldRowTop_ = oldRowTop;
    progress_ = 0;
  } else {
    oldContent_.reset();
    progress_ = 1;
    panel_->place(target);
  }
  if (split) {
    if (!proof_) proof_ = screen_->createWindow([this] { paintProof(); }, [this] { paintProof(); });
    if (!proof_->mapped) proof_->setBlur(blurs());
    proofContent_ = content;
    int proofWindowWidth = static_cast<int>(std::ceil(proofWidth(content) * scale_));
    int proofLeft = std::max(0, std::min(caret.left() - static_cast<int>(std::lround(kAnchorInset * scale_)), screen_->width() - proofWindowWidth));
    proof_->place({proofLeft, proofBelow_ ? caret.top() - gap - proofWindowHeight : caret.bottom() + gap, proofWindowWidth, proofWindowHeight});
    proof_->setOpacity(fadeAlpha(panelFade_));
    proof_->map(ic);
  } else if (proofContent_) {
    proofContent_.reset();
    proof_->unmap();
  }
  panel_->setOpacity(fadeAlpha(panelFade_));  // before the window shows
  panel_->map(ic);
  paintPanel();
  if (badge_ && badge_->mapped) {  // the badge and the panel both sit under the caret
    avoidPanel();
    paintBadge();
  }
  if (hint_ && hint_->mapped) {  // beside the panel, which may have moved or grown
    placeHint();
    paintHint();
  }
  if (sliding_ || resizing_ || panelFade_.start) startTimer(panelTimer_, &Panel::tickPanel);
  screen_->sync();
  ReleaseFontPages();
}

PanelHit Panel::hitPanel(int x, int y) const {
  if (!clicked || !owner_ || !content_ || panelFade_.hiding() || x < 0) return {};
  return HitCandidates(cells_, !content_->pageLabel.empty() && !content_->vertical, cellsRight(), x / scale_, y / scale_ - shownRowTop());
}

void Panel::clickPanel(int x, int y) {
  PanelHit hit = hitPanel(x, y);
  if (hit.kind != PanelHit::kNone) clicked(*owner_, hit);
}

void Panel::hoverPanel(int x, int y) {
  PanelHit hit = hitPanel(x, y);
  if (hit.kind != PanelHit::kCandidate) hit = {};
  if (hit.kind == hover_.kind && hit.row == hover_.row && hit.index == hover_.index) return;
  hover_ = hit;
  paintPanel();
}

// From where the window is now, so one fading out turns back. False without a
// compositor, as a window then has no alpha to fade with, and with reduced motion.
bool Panel::startFade(Fade& fade, float to) {
  if (!screen_->composited() || ReducesMotion()) return false;
  float from = fade.start ? fadeAlpha(fade) : to > 0 ? 0 : 1;
  fade = {NowMs(), from, to};
  return true;
}

float Panel::fadeAlpha(const Fade& fade) const {
  if (!fade.start) return 1;
  float t = std::min(1.f, static_cast<float>(NowMs() - fade.start) / kWindowFadeMs);
  return fade.from + (fade.to - fade.from) * t;
}

// Ends a fade whose time is up; whether that was a window fading out.
bool Panel::endFade(Fade& fade, uint64_t now) {
  if (!fade.start || now - fade.start < static_cast<uint64_t>(kWindowFadeMs)) return false;
  bool out = fade.hiding();
  fade = {};
  return out;
}

bool Panel::tickPanel() {
  if (!panel_->mapped) {  // its connection closed
    if (panelFade_.hiding()) finishHide();
    return false;
  }
  uint64_t now = NowMs();
  bool hintFaded = hintFade_.start != 0;  // paints once more when it ends, at full strength
  if (endFade(hintFade_, now)) finishHideHint();
  if (endFade(panelFade_, now)) {
    finishHide();
    return false;
  }
  if (sliding_ && now - slideStart_ >= static_cast<uint64_t>(kSlideMs)) sliding_ = false;
  if (resizing_) {
    float t = std::min(1.f, static_cast<float>(now - resizeStart_) / kResizeMs);
    float e = Ease(t);
    auto mix = [e](int a, int b) { return static_cast<int>(std::lround(a + (b - a) * e)); };
    int left = mix(frameFrom_.x, frameTo_.x), top = mix(frameFrom_.y, frameTo_.y);
    int right = mix(frameFrom_.x + frameFrom_.width, frameTo_.x + frameTo_.width);
    int bottom = mix(frameFrom_.y + frameFrom_.height, frameTo_.y + frameTo_.height);
    panel_->place({left, top, right - left, bottom - top});
    progress_ = e;
    if (t >= 1) {
      resizing_ = false;
      oldContent_.reset();
    }
  }
  paintPanel();
  if (hintFaded) paintHint();
  return sliding_ || resizing_ || panelFade_.start || hintFade_.start;
}

void Panel::hide(const fcitx::InputContext& ic) {
  if (!panel_ || &ic != owner_) return;
  owner_ = nullptr;  // ic may be going away; the fade needs only what it drew
  hideHint();
  if (panel_->mapped && startFade(panelFade_, 0)) {
    startTimer(panelTimer_, &Panel::tickPanel);
    return;
  }
  finishHide();
}

void Panel::finishHide() {
  if (panelTimer_) panelTimer_->setEnabled(false);
  sliding_ = resizing_ = false;
  panelFade_ = {};
  oldContent_.reset();
  progress_ = 1;
  panel_->unmap();
  content_.reset();
  if (proofContent_) {
    proofContent_.reset();
    proof_->unmap();
  }
  if (hint_) finishHideHint();
  ReleaseFontPages();
}

// MARK: Tab hint

void Panel::showHint(fcitx::InputContext& ic, const PanelContent& hint) {
  if (!ok() || !panel_ || !panel_->mapped || &ic != owner_) return;
  if (!hint_) hint_ = screen_->createWindow([this] { paintHint(); }, [this] { paintHint(); });
  if (!hint_->mapped || hintFade_.hiding()) {
    hint_->setBlur(blurs());
    startFade(hintFade_, 1);
  }
  fadingHint_.reset();
  bool hadHint = hintContent_.has_value();
  hintContent_ = hint;
  // Placed without room for a hint under it, the window may have to go above the text now.
  if (!hadHint && !proofBelow_) show(ic, givenContent(), anchor_);
  placeHint();
  hint_->setOpacity(fadeAlpha(hintFade_));
  hint_->map(ic);
  paintHint();
  if (hintFade_.start) startTimer(panelTimer_, &Panel::tickPanel);
  screen_->sync();
}

void Panel::hideHint() {
  if (!hint_ || hintFade_.hiding()) return;
  if (hintContent_) fadingHint_ = std::move(hintContent_);
  hintContent_.reset();
  if (hint_->mapped && fadingHint_ && startFade(hintFade_, 0)) {
    startTimer(panelTimer_, &Panel::tickPanel);
    return;
  }
  finishHideHint();
}

void Panel::finishHideHint() {
  hintFade_ = {};
  hint_->unmap();
  hintContent_.reset();
  fadingHint_.reset();
}

int Panel::hintHeight() const {
  return static_cast<int>(std::ceil((kProofPad + kProofLine + kProofPad) * scale_));
}

// Its left edge on the panel's, kept on screen, on the panel's side away from the
// text: below it under the text, above it over the text (show() leaves the room).
// shortcut: on Wayland the compositor turns each popup by its own height, so a hint the panel's
// side cannot fit can open on the other; place both from one popup if that shows.
void Panel::placeHint() {
  if (!hintContent_) return;
  const Frame& next = resizing_ ? frameTo_ : panel_->frame;
  int width = static_cast<int>(std::ceil(proofWidth(*hintContent_) * scale_)), height = hintHeight();
  int gap = static_cast<int>(std::lround(kHintGap * scale_));
  int left = std::max(0, std::min(next.x, screen_->width() - width));
  int top = proofBelow_ ? next.y - gap - height : next.y + next.height + gap;
  hint_->place({left, top, width, height});
}

void Panel::paintHint() {
  const std::optional<PanelContent>& shown = hintContent_ ? hintContent_ : fadingHint_;
  if (shown && hint_->mapped) paintProofWindow(*hint_, *shown, fadeAlpha(hintFade_));
}

void Panel::paintPanel() {
  if (!content_ || !panel_->mapped) return;
  cairo_t* cr = panel_->beginPaint();
  if (!cr) return;
  bool blurred = panel_->blurred;
  cairo_push_group(cr);
  setFontOptions(blurred);
  pango_cairo_update_context(cr, context_);
  cairo_scale(cr, scale_, scale_);
  float width = panel_->frame.width / scale_, height = panel_->frame.height / scale_;

  DrawBackground(cr, width, height, rounded_, blurred, light_);

  // The proof row hugs the edge next to the text (the bottom above it), so it stays put while
  // the window resizes; when it comes, goes or changes sides, it fades between its places.
  bool moves = proofMoves();
  if (moves && oldContent_->showsProof) drawProofRow(cr, *oldContent_, oldProofBelow_, 1 - progress_, width, height);
  if (content_->showsProof) drawProofRow(cr, *content_, proofBelow_, moves ? progress_ : 1, width, height);
  if (!content_->rows.empty()) {
    // While the window grows above the text, rows laid out for the final size
    // would run over the pinned proof row; keep them above it.
    bool clip = !moves && proofBelow_ && content_->showsProof;
    if (clip) {
      cairo_save(cr);
      cairo_rectangle(cr, 0, 0, width, height - proofHeight() - 1);
      cairo_clip(cr);
    }
    drawCandidates(cr, shownRowTop(), width);
    if (clip) cairo_restore(cr);
  }

  cairo_pop_group_to_source(cr);
  float alpha = fadeAlpha(panelFade_);
  PaintGroup(cr, panel_->setOpacity(alpha) ? 1 : alpha);
  panel_->endPaint(cr);
  paintProof();  // fades with the candidate window
}

void Panel::paintProof() {
  if (proofContent_ && proof_->mapped) paintProofWindow(*proof_, *proofContent_, fadeAlpha(panelFade_));
}

// A window showing a proof row alone: the Tab hint, or 直式's proof row.
void Panel::paintProofWindow(Window& window, const PanelContent& content, float alpha) {
  cairo_t* cr = window.beginPaint();
  if (!cr) return;
  bool blurred = window.blurred;
  cairo_push_group(cr);
  setFontOptions(blurred);
  pango_cairo_update_context(cr, context_);
  cairo_scale(cr, scale_, scale_);
  float width = window.frame.width / scale_, height = window.frame.height / scale_;
  DrawBackground(cr, width, height, rounded_, blurred, light_);
  drawProof(cr, content, 0, width);
  cairo_pop_group_to_source(cr);
  PaintGroup(cr, window.setOpacity(alpha) ? 1 : alpha);
  window.endPaint(cr);
}

// A proof row, with the line between it and the rows, at the edge next to the text.
void Panel::drawProofRow(cairo_t* cr, const PanelContent& c, bool below, float alpha, float width, float height) {
  float rowHeight = ProofRowHeight(c);
  float top = below ? height - rowHeight : 0;
  cairo_push_group(cr);
  if (!c.rows.empty()) {
    SetColor(cr, PaletteOf(light_).line, panel_->blurred ? 0.6f : 1);
    cairo_rectangle(cr, 0, below ? top - 1 : rowHeight, width, 1);
    cairo_fill(cr);
  }
  drawProof(cr, c, top, width);
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, alpha);
}

void Panel::drawProof(cairo_t* cr, const PanelContent& c, float top, float windowWidth) {
  float x = kProofLeft;
  // The line stays centered; marks sit in the space below it, so they come and
  // go without moving the text.
  float lineTop = top + kProofPad;
  const Palette& colors = PaletteOf(light_);
  if (!c.spelling.empty()) {
    SetColor(cr, colors.muted);
    Line(layout(c.spelling, proofFont_)).draw(cr, x, lineTop, kProofLine);
    lineTop += kProofLine;
  }
  float markTop = lineTop + kProofLine + kMarkGap;
  const uint32_t accentSoft = light_ ? theme_.lightAccentSoft : theme_.accentSoft;
  if (!c.keyHint.empty()) {
    float w = keyWidth(c);
    float right = windowWidth - kProofRight;
    float capTop = lineTop + (kProofLine - kKeyHeight) / 2, capBottom = capTop + kKeyHeight;
    // A key: a face with a hairline edge, raised on a darker lip along its bottom.
    cairo_set_source_rgba(cr, 0, 0, 0, colors.lip);
    cairo_set_line_width(cr, kKeyLip);
    cairo_move_to(cr, right - w + kKeyRadius, capBottom + kKeyLip / 2);
    cairo_line_to(cr, right - kKeyRadius, capBottom + kKeyLip / 2);
    cairo_stroke(cr);
    RoundedRect(cr, right - w + 0.25, capTop + 0.25, right - 0.25, capBottom - 0.25, kKeyRadius);
    SetColor(cr, colors.muted, 0.16f);
    cairo_fill_preserve(cr);
    SetColor(cr, colors.muted, 0.35f);
    cairo_set_line_width(cr, 0.5);
    cairo_stroke(cr);
    Line key(layout(c.keyHint, keyFont_));
    SetColor(cr, colors.text);
    key.draw(cr, right - w + (w - key.width) / 2, capTop, kKeyHeight);
  }
  if (!c.replacedText.empty()) {
    Line replaced(layout(c.replacedText, proofFont_));
    PangoAttrList* attributes = pango_attr_list_new();
    pango_attr_list_insert(attributes, pango_attr_strikethrough_new(TRUE));
    pango_layout_set_attributes(replaced.layout, attributes);
    pango_attr_list_unref(attributes);
    SetColor(cr, colors.muted);
    replaced.draw(cr, x, lineTop, kProofLine);
    x += replaced.width;
    Line arrow(layout(kReplacedArrow, proofFont_));
    arrow.draw(cr, x, lineTop, kProofLine);
    x += arrow.width;
  }
  uint32_t length = 0;
  for (const std::string& segment : c.segments) length += Utf16Length(segment);
  const bool hint = !c.replacedText.empty();  // a conversion preview, not the proof row's Tab
  // The pending reading, or a caret line when there is none, sits at the cursor.
  auto drawCursor = [&](float& at) {
    if (!c.pendingReading.empty()) {
      Line line(layout(c.pendingReading, proofFont_));
      SetColor(cr, colors.muted);
      line.draw(cr, at, lineTop, kProofLine);
      at += line.width;
    } else if (c.caret < length && c.activeSegment < 0) {
      SetColor(cr, accentSoft);
      cairo_rectangle(cr, at, lineTop + 1, 1, kProofLine - 2);
      cairo_fill(cr);
    }
  };
  if (c.caret == 0) drawCursor(x);
  uint32_t start = 0;
  for (size_t i = 0; i < c.segments.size(); i++) {
    const std::string& segment = c.segments[i];
    uint32_t segmentLength = Utf16Length(segment);
    bool active = static_cast<int>(i) == c.activeSegment;
    // A conversion preview shows its result in full text color.
    uint32_t color = active ? accentSoft : hint ? colors.text : colors.muted;
    float left = x;
    uint32_t split = c.caret > start && c.caret < start + segmentLength ? c.caret - start : 0;
    auto drawText = [&](const std::string& text) {
      Line line(layout(text, proofFont_));
      SetColor(cr, color);
      line.draw(cr, x, lineTop, kProofLine);
      x += line.width;
    };
    if (split) {
      size_t bytes = Utf8Bytes(segment, split);
      drawText(segment.substr(0, bytes));
      drawCursor(x);
      drawText(segment.substr(bytes));
    } else {
      drawText(segment);
    }
    bool doubtful = i < c.doubtful.size() && c.doubtful[i];
    if (active || doubtful) {
      SetColor(cr, accentSoft, active ? 1 : kDoubtMarkAlpha);
      RoundedRect(cr, left + kMarkInset, markTop, x - kMarkInset, markTop + kMarkHeight, 1);
      cairo_fill(cr);
    }
    start += segmentLength;
    if (c.caret == start && start > 0) drawCursor(x);
  }
}

void Panel::drawCandidates(cairo_t* cr, float top, float windowWidth) {
  float cellHeight = kCellTop + kCellLine + kCellBottom;
  Rect pill = shownSelectionRect();
  pill.top += top;
  pill.bottom += top;
  const Palette& colors = PaletteOf(light_);
  if (!pill.empty()) {
    if (content_->selectedRow >= 0) {
      SetColor(cr, content_->excluding ? kDanger : theme_.accent);
    } else {
      SetColor(cr, colors.text, kGuessAlpha);
    }
    RoundedRect(cr, pill.left, pill.top, pill.right, pill.bottom, kPillRadius);
    cairo_fill(cr);
  }
  float labelWidth = width("6", labelFont_);
  for (size_t r = 0; r < content_->rows.size(); r++) {
    float rowTop = top + kRowTop + r * (cellHeight + kCellGap);
    bool labeled = static_cast<int>(r) == std::max(0, content_->selectedRow);  // as selectionRect says
    const auto& row = content_->rows[r];
    for (size_t i = 0; i < row.size(); i++) {
      float x = cells_[r][i].left, cellTop = rowTop + cells_[r][i].top;
      bool on = labeled && content_->selectedRow >= 0 && static_cast<int>(i) == content_->selection;  // on the accent
      if (!on && hover_.kind == PanelHit::kCandidate && hover_.row == static_cast<int>(r) && hover_.index == static_cast<int>(i)) {
        SetColor(cr, colors.text, kHoverAlpha);
        RoundedRect(cr, x, cellTop, x + cells_[r][i].width, cellTop + cellHeight, kPillRadius);
        cairo_fill(cr);
      }
      Line word(layout(row[i], candidateFont_));
      float wordTop = cellTop + kCellTop + (kCellLine - word.height) / 2;
      if (labeled) {
        // The label shares the candidate's baseline.
        Line label(layout(std::to_string(i + 1), labelFont_));
        if (on) {
          cairo_set_source_rgba(cr, 1, 1, 1, 0.72);
        } else {
          SetColor(cr, colors.muted);
        }
        label.draw(cr, x + kCellSide, wordTop + word.baseline - label.baseline);
      }
      if (on) {
        cairo_set_source_rgb(cr, 1, 1, 1);
      } else {
        SetColor(cr, colors.text);
      }
      word.draw(cr, x + kCellSide + labelWidth + kLabelGap, wordTop);
    }
  }
  if (!content_->pageLabel.empty()) {  // the chevron and page label sit on the first row
    float x = windowWidth - kChevronInset - kChevronWidth, middle = top + kChevronMiddle;
    if (content_->vertical) {  // no grid to unfold: ←→ turn the pages, so the label alone, under the column
      SetColor(cr, colors.muted);
      Line page(layout(content_->pageLabel, pageFont_));
      const CellBox& first = cells_[0][0];
      page.draw(cr, first.left + first.width - kCellSide - page.width, top + RowsHeight(cells_) - kRowBottom, kPageLine);
      return;
    }
    float tip = content_->expanded ? -kChevronHeight / 2 : kChevronHeight / 2;  // up or down
    SetColor(cr, colors.muted);
    cairo_save(cr);
    cairo_move_to(cr, x, middle - tip);
    cairo_line_to(cr, x + kChevronWidth / 2, middle + tip);
    cairo_line_to(cr, x + kChevronWidth, middle - tip);
    cairo_set_line_width(cr, kChevronLine);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke(cr);
    cairo_restore(cr);
    Line page(layout(content_->pageLabel, pageFont_));
    page.draw(cr, x - kChevronGap - page.width, top + kRowTop + kCellTop, kCellLine);
  }
}

void Panel::follow(fcitx::InputContext& ic, const fcitx::Rect& anchor) {
  if (!ok()) return;
  use(ic);
  if (badge_ && badge_->mapped) {
    placeBadge(screen_->caret(ic, anchor));
    paintBadge();
  }
  if (&ic == owner_ && content_ && panel_->mapped) show(ic, givenContent(), anchor);
}

// MARK: Badge

void Panel::showBadge(fcitx::InputContext& ic, const std::string& label, const fcitx::Rect& anchor) {
  badgeLabel_ = label;
  dictation_.reset();
  dictationLeaving_ = false;
  openBadge(ic, anchor);
}

void Panel::showDictation(fcitx::InputContext& ic, const DictationView& view, const fcitx::Rect& anchor) {
  if (view.state == DictationView::kHidden) {
    if (!dictation_ || dictationLeaving_) return;
    if (!badge_ || !badge_->mapped) return hideBadge();
    dictationLeaving_ = true;  // fades out as the badge does, as it last showed
    badgeStart_ = NowMs() - kBadgeFadeInMs - kBadgeHoldMs;
    startTimer(badgeTimer_, &Panel::tickBadge);
    return;
  }
  bool showing = dictation_ && !dictationLeaving_ && badge_ && badge_->mapped;
  bool resized = !showing || dictation_->label != view.label || dictation_->state != view.state;
  if (view.state == DictationView::kTranscribing && (!showing || dictation_->state != view.state)) breathStart_ = NowMs();
  dictation_ = view;
  dictationLeaving_ = false;
  if (!showing) return openBadge(ic, anchor);
  if (resized) placeBadge(badgeCaret_);
  paintBadge();
  if (view.state == DictationView::kTranscribing) startTimer(badgeTimer_, &Panel::tickBadge);  // to breathe
  screen_->sync();
}

void Panel::openBadge(fcitx::InputContext& ic, const fcitx::Rect& anchor) {
  if (!ok()) return;
  use(ic);
  scale_ = screen_->scale();
  light_ = light();
  if (!badge_) {
    badge_ = screen_->createWindow([this] { paintBadge(); },
                                   [this] {
                                     if (!badge_->mapped) return;
                                     placeBadge(badgeCaret_);
                                     paintBadge();
                                   });
  }
  badge_->needsCaret = !dictation_;  // dictation shows wherever it can, as it records
  placeBadge(screen_->caret(ic, anchor));
  badgeStart_ = NowMs();
  // Without a compositor a window cannot fade or round its corners: it shows square at full strength.
  badgeFades_ = screen_->composited() && !ReducesMotion();
  badgeAlpha_ = badgeFades_ ? 0 : 1;
  badge_->setBlur(blurs());  // the same appearance as the panel
  badge_->map(ic);
  paintBadge();
  startTimer(badgeTimer_, &Panel::tickBadge);
  screen_->sync();
}

// Under the caret, above it at the screen's end, beside the panel when they overlap.
float Panel::badgeContentWidth() const {
  if (!dictation_) return ModeGlyphOf(badgeLabel_) ? 0 : width(badgeLabel_, badgeFont_);  // a mode's glyph fits the square
  return DictationWidth(!dictation_->bars.empty(), dictation_->label.empty() ? 0 : width(dictation_->label, badgeFont_));
}

void Panel::placeBadge(const fcitx::Rect& caret) {
  badgeCaret_ = caret;
  int width = static_cast<int>(std::ceil(std::max(kBadgeSide, badgeContentWidth() + 2 * kBadgePadding) * scale_));
  int height = static_cast<int>(std::ceil(kBadgeSide * scale_));
  int gap = static_cast<int>(std::lround(kGapToText * scale_));
  int x = caret.left(), y = caret.bottom() + gap;
  if (badge_->above() || y + height > screen_->height()) y = caret.top() - gap - height;
  badge_->place({x, y, width, height});
  avoidPanel();
}

// Both hang from the caret, so their tops already line up: the badge moves to
// the panel's right, or its left when the screen ends; then the same for 直式's proof window.
void Panel::avoidPanel() {
  if (!badge_ || !panel_ || !panel_->mapped) return;
  auto avoid = [this](const Frame& p) {
    const Frame& b = badge_->frame;
    bool overlap = b.x < p.x + p.width && p.x < b.x + b.width && b.y < p.y + p.height && p.y < b.y + b.height;
    if (!overlap) return;
    int gap = static_cast<int>(std::lround(kGapToText * scale_));
    int x = p.x + p.width + gap;
    if (x + b.width > screen_->width()) x = p.x - gap - b.width;
    badge_->place({x, b.y, b.width, b.height});
  };
  avoid(resizing_ ? frameTo_ : panel_->frame);
  if (proofContent_) avoid(proof_->frame);
}

void Panel::hideBadge() {
  dictation_.reset();
  dictationLeaving_ = false;
  unmapBadge();
}

void Panel::unmapBadge() {
  if (!badge_) return;
  if (badgeTimer_) badgeTimer_->setEnabled(false);
  badge_->unmap();
}

// 120ms in, 800ms held, 250ms out; dictation stays in until it is hidden, breathing while it transcribes.
bool Panel::tickBadge() {
  if (!badge_->mapped) return false;
  float elapsed = static_cast<float>(NowMs() - badgeStart_);
  if (dictation_ && !dictationLeaving_) {
    badgeAlpha_ = badgeFades_ ? std::min(1.f, elapsed / kBadgeFadeInMs) : 1;
    paintBadge();
    return badgeAlpha_ < 1 || breathes();
  }
  if (elapsed >= kBadgeFadeInMs + kBadgeHoldMs + kBadgeFadeOutMs) {
    hideBadge();
    return false;
  }
  if (!badgeFades_) return true;
  badgeAlpha_ = elapsed < kBadgeFadeInMs                 ? elapsed / kBadgeFadeInMs
                : elapsed < kBadgeFadeInMs + kBadgeHoldMs ? 1
                                                          : 1 - (elapsed - kBadgeFadeInMs - kBadgeHoldMs) / kBadgeFadeOutMs;
  paintBadge();
  return true;
}

void Panel::paintBadge() {
  if (!badge_ || !badge_->mapped) return;
  cairo_t* cr = badge_->beginPaint();
  if (!cr) return;
  cairo_push_group(cr);
  setFontOptions(badge_->blurred);
  pango_cairo_update_context(cr, context_);
  cairo_scale(cr, scale_, scale_);
  float width = badge_->frame.width / scale_;
  const Palette& colors = PaletteOf(light_);
  RoundedRect(cr, 0.25, 0.25, width - 0.25, kBadgeSide - 0.25, badgeFades_ ? kWindowRadius : 0);
  SetColor(cr, colors.background, badge_->blurred ? kAcrylicTint : 1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 0, 0, 0, colors.edge);
  cairo_set_line_width(cr, 0.5);
  cairo_stroke(cr);
  SetColor(cr, colors.text);
  if (dictation_) {
    float x = (width - badgeContentWidth()) / 2;
    for (float bar : dictation_->bars) {
      float height = kBarMin + (kBarMax - kBarMin) * bar;
      RoundedRect(cr, x, (kBadgeSide - height) / 2, x + kBarWidth, (kBadgeSide + height) / 2, kBarWidth / 2);
      cairo_fill(cr);
      x += kBarWidth + kBarGap;
    }
    if (!dictation_->bars.empty()) x += kBarLabelGap - kBarGap;
    if (breathes()) SetColor(cr, colors.text, BreathAlpha(static_cast<float>(NowMs() - breathStart_)));
    if (!dictation_->label.empty()) Line(layout(dictation_->label, badgeFont_)).draw(cr, x, 0, kBadgeSide);
  } else if (std::optional<ModeGlyph> mode = ModeGlyphOf(badgeLabel_)) {
    // As the Windows badge: the fill knocks the glyph out so the backdrop shows through it; past the fill
    // the glyph is in the theme color.
    PangoFontDescription* font = Font(kTextFont, mode->glyph == "A" ? 18 : 17.5f, PANGO_WEIGHT_BOLD);
    Line glyph(layout(mode->glyph, font));
    pango_font_description_free(font);  // the layout keeps a copy
    float x = (width - glyph.width) / 2, split = mode->fullWidth ? width : width / 2;
    // 切換提示色: its own choice, the theme's, or the text color.
    int choice = settings_.get(Setting::kBadgeColor);
    uint32_t system = accentColor_.value_or(kNoColor);
    Theme theme = choice == kFollowTheme ? ThemeOf(settings_.get(Setting::kThemeColor), system, settings_.get(Setting::kCustomThemeColor))
                                         : ThemeOf(choice, system, settings_.get(Setting::kCustomBadgeColor));
    uint32_t accent = choice == kMonochrome ? colors.text : light_ ? theme.lightAccentSoft : theme.accentSoft;
    cairo_save(cr);
    RoundedRect(cr, 0.25, 0.25, width - 0.25, kBadgeSide - 0.25, badgeFades_ ? kWindowRadius : 0);
    cairo_clip(cr);
    cairo_push_group(cr);
    SetColor(cr, accent);
    cairo_rectangle(cr, 0, 0, split, kBadgeSide);
    cairo_fill(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
    glyph.draw(cr, x, 0, kBadgeSide);
    cairo_pop_group_to_source(cr);
    cairo_paint(cr);
    cairo_rectangle(cr, split, 0, width - split, kBadgeSide);
    cairo_clip(cr);
    SetColor(cr, accent);
    glyph.draw(cr, x, 0, kBadgeSide);
    cairo_restore(cr);
  } else {
    Line line(layout(badgeLabel_, badgeFont_));
    line.draw(cr, (width - line.width) / 2, 0, kBadgeSide);
  }
  cairo_pop_group_to_source(cr);
  PaintGroup(cr, badge_->setOpacity(badgeAlpha_) ? 1 : badgeAlpha_);
  badge_->endPaint(cr);
}

}  // namespace ProjectKey
