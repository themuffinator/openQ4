// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openq4::ui {

inline constexpr int kRainbowColorCount = 26;

struct ColorRgb {
	std::uint8_t r = 255, g = 255, b = 255;
	bool operator==(const ColorRgb&) const = default;
};

// Canonical Quake Live / CPMA 26-color rainbow palette (^a..^z), matching
// g_color_table[COLOR_INDEX_RAINBOW_A..Z] in src/idlib/Str.cpp.
const std::array<ColorRgb, kRainbowColorCount>& RainbowPalette() noexcept;
ColorRgb RainbowColor(int index) noexcept;

// Canonical escape paint attached to a visible character or active typing brush.
struct ColorPaint {
	enum class Kind : std::uint8_t { Default, Rainbow, Legacy, Rgb };
	Kind kind = Kind::Default;
	// Rainbow: 0..25 (^a..^z). Legacy: '1'..'9' or ':'. Rgb: r,g,b in 0..9.
	std::uint8_t a = 0, b = 0, c = 0;

	static constexpr ColorPaint Default() noexcept { return {}; }
	static constexpr ColorPaint Rainbow(int index) noexcept {
		const int clamped = index < 0 ? 0 : (index >= kRainbowColorCount ? kRainbowColorCount - 1 : index);
		return {Kind::Rainbow, static_cast<std::uint8_t>(clamped), 0, 0};
	}
	static constexpr ColorPaint Legacy(char code) noexcept {
		return {Kind::Legacy, static_cast<std::uint8_t>(code), 0, 0};
	}
	static constexpr ColorPaint Rgb(int r, int g, int b) noexcept {
		auto clamp9 = [](int v) { return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 9 ? 9 : v)); };
		return {Kind::Rgb, clamp9(r), clamp9(g), clamp9(b)};
	}

	bool operator==(const ColorPaint&) const = default;
	bool IsDefault() const noexcept { return kind == Kind::Default; }
	// Resolves to display sRGB, falling back to defaultColor for Default paint.
	ColorRgb Resolve(ColorRgb defaultColor) const noexcept;
	// Returns 0..25 when this paint matches one of the 26 rainbow swatches
	// (including equivalent legacy codes like ^1->Red, ^2->Green, ^7->White), else -1.
	int NearestRainbowIndex() const noexcept;
};

enum class ParsedEscapeKind : std::uint8_t { None, Color, Icon, Command };

struct ParsedEscape {
	ParsedEscapeKind kind = ParsedEscapeKind::None;
	std::size_t length = 0;
	ColorPaint paint = ColorPaint::Default();
	bool setsColor = false;
	bool adjustsBrightness = false; // ^+ / ^-
	int brightnessDelta = 0;        // +1 for ^+, -1 for ^-
};

// Mirrors idStr::IsEscape / idStr::ColorEscapeLength without idLib dependencies.
ParsedEscape ParseColorEscape(std::string_view text, std::size_t offset) noexcept;
bool HasColorEscapes(std::string_view text) noexcept;

struct StyledChar {
	std::string utf8;          // One valid UTF-8 scalar
	ColorPaint paint;
	std::size_t rawStart = 0;  // Byte offset of this scalar in the source string
	std::size_t rawEnd = 0;
	std::size_t visStart = 0;  // Byte offset in the visible (caret-hidden) string
	std::size_t visEnd = 0;
};

struct ColoredString {
	std::string visible;       // Concatenated visible UTF-8 scalars (all escapes stripped)
	std::vector<StyledChar> chars;
};

// Parses an encoded Quake 4 string into visible UTF-8 scalars + per-scalar paints.
// Icons and repeat commands are stripped; color escapes update the active paint.
ColoredString ParseColoredString(std::string_view encoded);

// Optimally encodes a ColoredString back into minimal Quake 4 color escapes:
// - Leading Default emits 0 escape bytes.
// - Whitespace inherits adjacent run colors so invisible spaces never waste escape bytes.
// - Emits uppercase ^C before 3 ASCII digits and ^I before any 3 bytes to prevent collisions
//   (the engine also reads codes registered at run time as ^i icons).
// - Writes Rainbow 13 on a lone digit before another color, or ending the text, as ^c079, since
//   ^n<digit>^.. is a repeat (the game prints an escape after a name).
// - Suppresses trailing/dead escapes.
std::string EncodeColoredString(const ColoredString& input);

// Mapping between visible byte offsets and canonical raw byte offsets in `encoded`.
// Returned raw offsets are always valid UTF-8 boundaries in [0, encoded.size()].
std::size_t MapRawToVisibleOffset(const ColoredString& parsed, std::size_t rawOffset) noexcept;
std::size_t MapVisibleToRawOffset(const ColoredString& parsed, std::size_t encodedSize, std::size_t visOffset) noexcept;
std::size_t SnapVisibleBoundary(const ColoredString& parsed, std::size_t visOffset) noexcept;

// Returns the active paint immediately before `visCaret` (or Default at start/empty).
ColorPaint InheritedPaintAt(const ColoredString& parsed, std::size_t visCaret) noexcept;

// Paints visible bytes in [visFirst, visLast) with `paint`.
// Always computes `outNeededBytes`; writes `outEncoded` and returns true iff `outNeededBytes <= maxBytes`
// and the result reads back as the same visible text (a visible caret can make it read as an escape).
bool PaintVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast,
	ColorPaint paint, std::size_t maxBytes, std::string& outEncoded, std::size_t& outNeededBytes);

// Applies a budget-aware rainbow/palette gradient across [visFirst, visLast)
// (or the whole visible string when visFirst == visLast).
// If endpoints have two distinct rainbow hues and `preset < 0`, interpolates the
// shortest wheel arc between them; otherwise applies curated Quake presets (0..3).
// A band count whose result would not read back as the same visible text is not used.
bool ApplyGradientVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast,
	int preset, std::size_t maxBytes, std::string& outEncoded, std::size_t& outNeededBytes);

// Replaces visible bytes in [visFirst, visLast) with `inserted`.
// If `parseEscapesInInserted` is true, color escapes in `inserted` are parsed and preserved;
// otherwise each scalar in `inserted` is painted with `activeBrush`.
// Updates `outNewVisCaret` to the visible byte offset right after the inserted text.
// Returns false without exceeding `maxBytes` if the encoded result would overflow,
// or would not read back as the rebuilt visible text.
bool ReplaceVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast,
	std::string_view inserted, bool parseEscapesInInserted, ColorPaint activeBrush,
	std::size_t maxBytes, std::string& outEncoded, std::size_t& outNewVisCaret);

// Extracts the minimal color-encoded substring covering visible bytes [visFirst, visLast).
std::string CopyVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast);

// Strips all color escapes, leaving plain visible UTF-8 text.
std::string StripAllColorEscapes(std::string_view encoded);

// Builds safe inline RML for retained labels: colored runs become
// `<span style="color:rgba(r,g,b,a);">...</span>`, while Default runs remain
// unstyled encoded text so they inherit parent color (including hover/disabled states).
std::string BuildColoredRml(std::string_view encoded, std::uint8_t baseAlpha = 255);

// Sanitizes a color-capable string for retained UI display: strips control chars,
// malformed UTF-8, icons and repeat commands, while preserving valid color escapes.
// Escapes are read as the stripped text leaves them: it is sanitized again until stable.
// Neutralizes a leading `#str_` (even after leading color escapes) by prepending a space.
std::string SanitizeRetainedColoredText(std::string_view text, std::size_t maxBytes, int maxLines = 1);

} // namespace openq4::ui
