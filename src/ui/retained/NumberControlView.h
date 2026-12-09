// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once
#include "Runtime.h"
#include <functional>
#include <string_view>

namespace Rml { class Element; class ElementDocument; }
namespace openq4::ui {
struct TextRun;
using NumberTextRunQuery = std::function<std::shared_ptr<const TextRun>(std::uintptr_t,std::string_view,float)>;
using NumberValidationText = std::function<std::string(const NumberSpec&,const NumberEditView&,bool)>;
struct NumberTextHit {
	std::string control;
	NumberEditIdentity identity;
	std::size_t byteOffset = 0;
};
struct ColorEditorHit {
	enum class Kind { None, Panel, Swatch, Default, Gradient, SelectAll, Clear, Done };
	Kind kind = Kind::None;
	int swatch = -1;
	bool enabled = true;
	std::string control;
	NumberEditIdentity identity;
	bool operator==(const ColorEditorHit&) const = default;
};
// Derived field ink and hit geometry. The Interaction buffer is the only text
// authority. Native presentation is a complete byte-indexed snapshot, never a
// splice of the stable local draft. Up to 32 concurrent ranges share the authored
// vector composition artwork; derived DOM copies have no canonical IDs. All ink
// remains clipped by the authored viewport. No native input, clipboard, settings,
// focus or action is changed. Scalar LTR geometry does not qualify shaping/IME.
class NumberControlView {
public:
	NumberControlView();
	~NumberControlView();
	void Reset();
	// find resolves a canonical part's element; without it, the document is
	// searched for each part. The view reads the model's authored values
	// while it lives; the shared model keeps them.
	bool Initialize(std::shared_ptr<const DocumentModel>, Rml::ElementDocument&, NumberTextRunQuery,
		std::function<std::string(const std::string&)> translate,
		NumberValidationText validation, std::string& error,
		std::function<Rml::Element*(const std::string&)> find = {},
		Host* host = nullptr, RuntimeStatistics* statistics = nullptr);
	void SetViewport(int width, int height, bool touch);
	void SetSafeArea(float left, float top, float right, float bottom);
	// Inactive drafts retain their text/validation, with no editing ink. Failed
	// or pending font/layout queries hide stale ink; Hit/Geometry additionally
	// require the actual Rml line and boxes to match the settled painted run.
	bool Paint(const Interaction&, float dpRatio, double seconds, bool steadyCaret, float textScale = 1.f);
	// Captured control permits dragging outside its viewport; ordinary hits use
	// RmlUi's actual clipped element and must lie inside the field viewport.
	std::optional<NumberTextHit> Hit(Rml::Element* actualHit,float x,float y,
		const Interaction&,const std::string& captured = {}) const;
	ColorEditorHit HitColorEditor(float x, float y, const Interaction&) const;
	bool SetColorEditorHover(const ColorEditorHit& hover);
	bool SetColorEditorPressed(const ColorEditorHit& pressed);
	bool HasOpenColorEditor() const;
	bool ContainsColorEditorElement(Rml::Element* element) const;
	std::optional<NumberTextGeometry> Geometry(const std::string&,const Interaction&) const;
	// Reject attached/unsettled native editors. Measure current local bytes through
	// the same resolved font/run service
	// as Paint. The caller first updates Rml styles/layout. No stale painted line,
	// caret geometry or native input is used or published by this scalar-LTR query.
	std::shared_ptr<const TextRun> CommandRun(const std::string&, NumberEditIdentity,
		const Interaction&, std::string& error) const;
private:
	struct Impl;
	std::unique_ptr<Impl> impl;
};
} // namespace openq4::ui
