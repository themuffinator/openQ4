// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#include "NumberControlView.h"
#include "ColorText.h"
#include "FloatChars.h"
#include "PopupPlacement.h"
#include "TextRun.h"
#include "VectorElement.h"
#include <RmlUi/Core/Box.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/FontEngineInterface.h>
#include <RmlUi/Core/Property.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>

namespace openq4::ui {
namespace {
std::string Pixels(float value) {
	char buffer[64];
	const auto res = FloatToChars(buffer,buffer+sizeof(buffer),static_cast<double>(value));
	if (res.ec == std::errc{}) {
		std::string out(buffer,res.ptr);
		out += "px";
		return out;
	}
	return "0px";
}
std::string RgbaCss(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
	char buf[48];
	std::snprintf(buf, sizeof(buf), "rgba(%u,%u,%u,%u)",
		static_cast<unsigned>(r), static_cast<unsigned>(g),
		static_cast<unsigned>(b), static_cast<unsigned>(a));
	return buf;
}
std::string RgbCss(ColorRgb c, std::uint8_t a = 255) {
	return RgbaCss(c.r, c.g, c.b, a);
}
bool Within(Rml::Element* element,Rml::Element* root) {
	for (;element;element=element->GetParentNode()) if (element==root) return true;
	return false;
}
Bounds BoundsOf(const Rml::Rectanglef& rect) { return {rect.Left(),rect.Top(),rect.Width(),rect.Height()}; }
bool Finite(const Bounds& box) {
	return std::isfinite(box.x) && std::isfinite(box.y) && std::isfinite(box.width) && std::isfinite(box.height);
}
bool Same(float a,float b) { return std::isfinite(a) && std::isfinite(b) && std::abs(a-b)<=.01f; }
bool PointInElement(Rml::Element* element, float x, float y) {
	if (!element || !element->IsVisible(true)) return false;
	Rml::Rectanglef box;
	if (!Rml::ElementUtilities::GetBoundingBox(box, element, Rml::BoxArea::Border)) return false;
	return x >= box.Left() && x < box.Right() && y >= box.Top() && y < box.Bottom();
}
std::string Presented(const NumberEditView& view) {
	if (view.nativePresentation) return view.nativePresentation->text;
	if (!view.active || !view.composition) return view.state.text;
	const auto first=std::min(view.state.anchor,view.state.caret), last=std::max(view.state.anchor,view.state.caret);
	return view.state.text.substr(0,first)+view.composition->text+view.state.text.substr(last);
}
// A masked field's presentation: one '*' per scalar of its plain text, and
// the plain text's scalar boundaries, boundaries[i] being the plain byte
// offset of the mask's offset i. Text that starts inside a scalar has none.
struct Mask { std::string text; std::vector<std::size_t> boundaries; };
bool MaskOf(std::string_view plain,Mask& out) {
	if (!plain.empty() && (static_cast<unsigned char>(plain[0])&0xc0)==0x80) return false;
	Mask mask; mask.boundaries.reserve(plain.size()+1);
	for (std::size_t i=0;i<plain.size();++i) if ((static_cast<unsigned char>(plain[i])&0xc0)!=0x80) { mask.boundaries.push_back(i); mask.text+='*'; }
	mask.boundaries.push_back(plain.size());
	out=std::move(mask); return true;
}
// A plain offset's place in the mask; one inside a scalar has none.
std::optional<std::size_t> MaskOffset(const std::vector<std::size_t>& boundaries,std::size_t plain) {
	const auto at=std::lower_bound(boundaries.begin(),boundaries.end(),plain);
	if (at==boundaries.end() || *at!=plain) return {};
	return static_cast<std::size_t>(at-boundaries.begin());
}
// A number field's message may name its range: the first %s takes the
// field's minimum and the second its maximum, written to the field's decimal
// places where it limits them (0.01 to 30.00), else in their shortest exact
// decimals ("Enter a number from %s to %s.").
std::string RangeText(std::string message,const NumberSpec& spec) {
	if (spec.textField) return message;
	for (const double bound:{spec.minimum,spec.maximum}) {
		const auto at=message.find("%s");
		if (at==std::string::npos) break;
		char text[32];
		const auto written=spec.integer || spec.decimals>=0 ?
			FloatToChars(text,text+sizeof(text),bound,std::chars_format::fixed,spec.integer ? 0 : spec.decimals) :
			FloatToChars(text,text+sizeof(text),bound);
		message.replace(at,2,written.ec==std::errc{} ? std::string(text,written.ptr) : std::string());
	}
	return message;
}
PathCommand MakePathOp(PathOperation op, PathPoint p0 = {}) {
	PathCommand cmd;
	cmd.op = op;
	cmd.points[0] = p0;
	return cmd;
}
// Asymmetric 45-degree Quake 4 card silhouette (major chamfer top-right & bottom-left).
VectorPath ChamferedCardPath(const std::string& id, double majorCut, double minorCut,
	VectorColour fill, VectorColour strokeColour, double strokeWidth) {
	VectorPath vp;
	vp.id = id;
	const std::array<PathPoint, 8> pts{{
		{{0, 0}, {0, minorCut}},
		{{0, minorCut}, {0, 0}},
		{{1, -majorCut}, {0, 0}},
		{{1, 0}, {0, majorCut}},
		{{1, 0}, {1, -minorCut}},
		{{1, -minorCut}, {1, 0}},
		{{0, majorCut}, {1, 0}},
		{{0, 0}, {1, -majorCut}},
	}};
	vp.commands.push_back(MakePathOp(PathOperation::Move, pts[0]));
	for (std::size_t i = 1; i < pts.size(); ++i) vp.commands.push_back(MakePathOp(PathOperation::Line, pts[i]));
	vp.commands.push_back(MakePathOp(PathOperation::Close));
	vp.fill.type = PaintType::Solid;
	vp.fill.colour = fill;
	if (strokeWidth > 0) {
		vp.stroke.paint.type = PaintType::Solid;
		vp.stroke.paint.colour = strokeColour;
		vp.stroke.widthDp = strokeWidth;
		vp.stroke.minimumPixels = 1.0;
	}
	return vp;
}
VectorPath CornerMarkerPath() {
	VectorPath vp;
	vp.id = "marker";
	vp.commands.push_back(MakePathOp(PathOperation::Move, {{0, 0}, {0, 0}}));
	vp.commands.push_back(MakePathOp(PathOperation::Line, {{1, 0}, {0, 0}}));
	vp.commands.push_back(MakePathOp(PathOperation::Line, {{1, 0}, {1, 0}}));
	vp.commands.push_back(MakePathOp(PathOperation::Close));
	vp.fill.type = PaintType::Solid;
	vp.fill.colour = {0.89, 0.537, 0.0, 1.0}; // Quake orange marker
	return vp;
}
std::vector<std::array<std::uint8_t, 4>> BuildGlyphColors(const TextRun& run, const ColoredString& parsed,
	ColorRgb defaultColor, std::uint8_t defaultAlpha) {
	std::vector<std::array<std::uint8_t, 4>> out;
	out.reserve(run.glyphs.size());
	std::size_t charIdx = 0;
	for (const auto& glyph : run.glyphs) {
		while (charIdx + 1 < parsed.chars.size() && parsed.chars[charIdx].visEnd <= glyph.byteStart) {
			++charIdx;
		}
		ColorRgb c = defaultColor;
		if (charIdx < parsed.chars.size() && glyph.byteStart >= parsed.chars[charIdx].visStart &&
			glyph.byteStart < parsed.chars[charIdx].visEnd) {
			c = parsed.chars[charIdx].paint.Resolve(defaultColor);
		}
		out.push_back({c.r, c.g, c.b, defaultAlpha});
	}
	return out;
}
} // namespace

struct NumberControlView::Impl {
	struct Entry {
		NumberSpec spec;
		std::shared_ptr<const TextRun> run;
		// A masked field's plain scalar boundaries as painted (MaskOf); the
		// run measures the mask, so its offsets map back through these.
		std::vector<std::size_t> maskBoundaries;
		// For colorEscapes fields: parsed visible mapping of the currently painted string.
		ColoredString colorParsed;
		std::size_t colorRawSize = 0;
		NumberEditIdentity identity;
		std::optional<NativeTextSnapshot> nativePresentation;
		bool nativeUnsettled=false;
		// Derived siblings have no canonical IDs or semantic control identity.
		std::vector<Rml::ObserverPtr<Rml::Element>> compositions;
		// The text part, resolved once at Initialize for the destructor.
		Rml::ObserverPtr<Rml::Element> textElement;
		float scroll=0, baselineX=0, baselineY=0;
		std::uintptr_t font=0;
		float letterSpacing=0;
		Bounds localViewport,localCaret;
		double blinkEpoch=0;
		bool geometryReady=false,wasActive=false;
	};
	struct ColorEditorUi {
		static constexpr int kActionCount = 5;
		Rml::ObserverPtr<Rml::Element> root;
		Rml::ObserverPtr<Rml::Element> frame;
		Rml::ObserverPtr<Rml::Element> marker;
		Rml::ObserverPtr<Rml::Element> title;
		Rml::ObserverPtr<Rml::Element> activeChip;
		Rml::ObserverPtr<Rml::Element> modeLabel;
		Rml::ObserverPtr<Rml::Element> budgetLabel;
		Rml::ObserverPtr<Rml::Element> barTrack;
		Rml::ObserverPtr<Rml::Element> barFill;
		Rml::ObserverPtr<Rml::Element> barDelta;
		Rml::ObserverPtr<Rml::Element> matrixBox;
		std::array<Rml::ObserverPtr<Rml::Element>, kRainbowColorCount> swatches{};
		std::array<Rml::ObserverPtr<Rml::Element>, kRainbowColorCount> swatchInner{};
		std::array<Rml::ObserverPtr<Rml::Element>, kActionCount> actions{};
		std::array<Rml::ObserverPtr<Rml::Element>, kActionCount> actionLabels{};
		bool open = false;
		std::string activeControl;
		NumberEditIdentity activeIdentity;
		// Memoized feasibility cache keyed on (rawText, visA, visC, maxBytes, nextGradPreset)
		// so steady-state hover/blink frames skip 27x PaintVisibleRange + gradient binary search.
		bool feasibilityValid = false;
		std::string cachedRawText;
		std::size_t cachedVisA = 0, cachedVisC = 0, cachedMaxBytes = 0;
		int cachedGradPreset = 0;
		std::array<bool, kRainbowColorCount> swatchFits{};
		std::array<std::size_t, kRainbowColorCount> swatchNeeded{};
		bool defaultFits = true;
		std::size_t defaultNeeded = 0;
		bool gradientFits = true;
		std::size_t gradientNeeded = 0;
		bool clearEnabled = false;
		std::size_t clearNeeded = 0;
		ColorEditorHit hover;
		ColorEditorHit pressed;
	};
	struct Applied { std::string requested; std::optional<Rml::Property> property; std::string actual; };
	Rml::ElementDocument* document=nullptr;
	Rml::ObserverPtr<Rml::Element> documentObserver;
	std::function<Rml::Element*(const std::string&)> find;
	NumberTextRunQuery query;
	std::function<std::string(const std::string&)> translate;
	NumberValidationText validation;
	Host* host = nullptr;
	RuntimeStatistics* statistics = nullptr;
	int viewWidth = 1280, viewHeight = 720;
	bool touchMode = false;
	float safeLeft = 0, safeTop = 0, safeRight = 0, safeBottom = 0;
	std::map<std::string,Entry> entries;
	ColorEditorUi colorUi;
	// The model's authored values by node, read in place; `model` keeps them.
	std::shared_ptr<const DocumentModel> model;
	std::unordered_map<std::string_view,const std::map<std::string,Value>*> authored;
	std::map<Rml::Element*,std::map<std::string,Applied>> applied;
	const std::map<std::string,Value>& Authored(const std::string& id) const { return *authored.at(id); }
	~Impl() {
		// Runtime normally resets us before closing the document. Observers also
		// make destruction safe if its DOM has already been released, and never
		// call `find`, whose owner may have released its element index first.
		for (auto& [id,entry]:entries) {
			if (auto* textEl = dynamic_cast<VectorElement*>(entry.textElement.get())) textEl->ClearColoredTextRun();
			for (auto& observer:entry.compositions)
				if (auto* element=observer.get()) if (auto* parent=element->GetParentNode()) parent->RemoveChild(element);
		}
		if (auto* root = colorUi.root.get()) {
			if (auto* parent = root->GetParentNode()) parent->RemoveChild(root);
		}
	}
	std::string Label(const char* key, const char* fallback) const {
		if (!translate) return fallback;
		const std::string out = translate(key);
		if (out.empty() || out == key) return fallback;
		return out;
	}
	Rml::Element* Element(const std::string& id) const { return (!document || !documentObserver.get()) ? nullptr : find ? find(id) : document->GetElementById(id); }
	bool Property(const std::string& id,const std::string& key,const std::string& value) {
		return Property(Element(id),key,value);
	}
	bool Property(Rml::Element* element,const std::string& key,const std::string& value) {
		if (!element) return false;
		auto& previous=applied[element][key]; const auto* current=element->GetLocalProperty(key);
		if (previous.requested==value && current && previous.property && *previous.property==*current) return false;
		if (!element->SetProperty(key,value)) return false;
		previous.requested=value; current=element->GetLocalProperty(key);
		if (current) previous.property=*current; else previous.property.reset();
		return true;
	}
	bool Text(Rml::Element* element, const std::string& value) {
		if (!element) return false;
		auto& previous=applied[element]["text"];
		if (previous.requested==value && previous.actual==element->GetInnerRML()) return false;
		element->SetInnerRML(Rml::StringUtilities::EncodeRml(value)); previous.requested=value; previous.actual=element->GetInnerRML(); return true;
	}
	bool Text(const std::string& id,const std::string& value) {
		return Text(Element(id),value);
	}
	bool Display(const std::string& id,bool visible) { return Display(Element(id),id,visible); }
	bool Display(Rml::Element* element,const std::string& id,bool visible) {
		const auto& properties=Authored(id); const auto found=properties.find("display");
		const auto shown=found!=properties.end() && found->second.text!="none" ? found->second.text : "block";
		return Property(element,"display",visible ? shown : "none");
	}
	bool HideEditing(Entry& entry) {
		entry.geometryReady=false; entry.run.reset();
		bool changed=Display(entry.spec.caret,false);
		changed|=Display(entry.spec.selection,false); changed|=Display(entry.spec.composition,false);
		for (auto& part:entry.compositions) changed|=Display(part.get(),entry.spec.composition,false);
		return changed;
	}
	void DefaultTextColor(const std::string& id, ColorRgb& outColor, std::uint8_t& outAlpha) const {
		outColor = {255, 190, 35}; // Quake 4 VALUE amber fallback
		outAlpha = 255;
		const auto it = authored.find(id);
		if (it == authored.end() || !it->second) return;
		const auto found = it->second->find("color");
		if (found != it->second->end() && found->second.type == ValueType::Colour) {
			const auto& d = found->second.data;
			auto toByte = [](double v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
			outColor = {toByte(d[0]), toByte(d[1]), toByte(d[2])};
			outAlpha = toByte(d[3]);
		}
	}
	static bool OwnedCompositionProperty(Rml::PropertyId key) {
		using P=Rml::PropertyId;
		return key==P::Left || key==P::Top || key==P::Width || key==P::Height ||
			key==P::Display || key==P::Position || key==P::Transform;
	}
	// Clone does not copy the first-party vector geometry owned by its instancer.
	// Copy it explicitly, and remove every ID before attaching the new subtree.
	static bool CopyArtwork(Rml::Element& target,const Rml::Element& source) {
		target.SetId("");
		if (auto* vector=dynamic_cast<VectorElement*>(&target)) {
			const auto* original=dynamic_cast<const VectorElement*>(&source); if (!original) return false;
			vector->CopyArtworkFrom(*original);
		}
		if (target.GetNumChildren()!=source.GetNumChildren()) return false;
		for (int i=0;i<source.GetNumChildren();++i)
			if (!CopyArtwork(*target.GetChild(i),*source.GetChild(i))) return false;
		return true;
	}
	// Bindings and timelines can change authored artwork styling. Mirror those
	// current styles without resetting the view-owned root rectangle each frame.
	static bool MirrorArtwork(Rml::Element& target,Rml::Element& source,bool root=true) {
		bool changed=false;
		const auto& current=source.GetLocalStyleProperties();
		std::vector<Rml::PropertyId> removed;
		for (const auto& [key,value]:target.GetLocalStyleProperties())
			if (!(root && OwnedCompositionProperty(key)) && !current.contains(key)) removed.push_back(key);
		for (auto key:removed) { target.RemoveProperty(key); changed=true; }
		for (const auto& [key,value]:current) if (!(root && OwnedCompositionProperty(key))) {
			const auto* old=target.GetLocalProperty(key);
			if (!old || *old!=value) { target.SetProperty(key,value); changed=true; }
		}
		if (target.GetClassNames()!=source.GetClassNames()) { target.SetClassNames(source.GetClassNames()); changed=true; }
		if (source.GetTagName()=="#text") {
			auto& a=static_cast<Rml::ElementText&>(target); auto& b=static_cast<Rml::ElementText&>(source);
			if (a.GetText()!=b.GetText()) { a.SetText(b.GetText()); changed=true; }
		}
		for (int i=0;i<source.GetNumChildren() && i<target.GetNumChildren();++i)
			changed|=MirrorArtwork(*target.GetChild(i),*source.GetChild(i),false);
		return changed;
	}
	static bool SameArtworkShape(const Rml::Element& a,const Rml::Element& b) {
		if (a.GetTagName()!=b.GetTagName() || a.GetNumChildren()!=b.GetNumChildren()) return false;
		for (int i=0;i<a.GetNumChildren();++i) if (!SameArtworkShape(*a.GetChild(i),*b.GetChild(i))) return false;
		return true;
	}
	bool EnsureCompositions(Entry& entry,std::size_t count,bool& changed) {
		if (count>32) return false;
		auto* source=Element(entry.spec.composition); auto* viewport=Element(entry.spec.viewport);
		if (!source || source->GetParentNode()!=viewport) return false;
		while (entry.compositions.size()+1<count) {
			auto copy=source->Clone(); if (!copy || !CopyArtwork(*copy,*source)) return false;
			auto* previous=entry.compositions.empty() ? source : entry.compositions.back().get();
			if (!previous) return false;
			auto observer=copy->GetObserverPtr();
			entry.compositions.push_back(observer);
			viewport->InsertBefore(std::move(copy),previous->GetNextSibling()); changed=true;
		}
		for (auto& part:entry.compositions) {
			if (!part || part->GetParentNode()!=viewport) return false;
			if (!SameArtworkShape(*part.get(),*source)) {
				auto copy=source->Clone(); if (!copy || !CopyArtwork(*copy,*source)) return false;
				auto* old=part.get(); auto observer=copy->GetObserverPtr();
				viewport->InsertBefore(std::move(copy),old); applied.erase(old); viewport->RemoveChild(old);
				part=observer; changed=true;
			}
			changed|=MirrorArtwork(*part.get(),*source);
		}
		return true;
	}
	bool SamePresentation(const Entry& entry,const NumberEditView& edit) const {
		return entry.nativePresentation==edit.nativePresentation && entry.nativeUnsettled==edit.nativeUnsettled;
	}
	// A Paint pass may set offsets which RmlUi has not laid out yet. Queries
	// become usable only when the actual line, viewport and caret match that pass.
	bool Fresh(const Entry& entry) const {
		if (!entry.geometryReady || !entry.run) return false;
		auto* viewport=Element(entry.spec.viewport); auto* parent=Element(entry.spec.text); auto* caret=Element(entry.spec.caret);
		if (!viewport || !parent || !caret || !viewport->IsVisible(true) || !parent->IsVisible(true) || !caret->IsVisible(true)) return false;
		auto* typography=parent;
		Rml::Vector2f line;
		if (!entry.run->text.empty()) {
			if (parent->GetNumChildren()!=1 || parent->GetChild(0)->GetTagName()!="#text") return false;
			auto* ink=static_cast<Rml::ElementText*>(parent->GetChild(0));
			if (ink->GetLines().size()!=1 || ink->GetLines()[0].text!=entry.run->text) return false;
			typography=ink; line=ink->GetLines()[0].position;
		} else {
			const auto font=parent->GetFontFaceHandle(); if (!font || font!=entry.font) return false;
			auto* fontEngine=Rml::GetFontEngineInterface(); if (!fontEngine) return false;
			const auto& metrics=fontEngine->GetFontMetrics(font);
			line={0,(parent->GetComputedValues().line_height().value-metrics.ascent-metrics.descent)*.5f+metrics.ascent};
		}
		if (typography->GetFontFaceHandle()!=entry.font || typography->GetComputedValues().letter_spacing()!=entry.letterSpacing) return false;
		const auto baseline=typography->GetAbsoluteOffset(Rml::BoxArea::Content).Round()+line;
		const auto vp=viewport->GetAbsoluteOffset(Rml::BoxArea::Content),vs=viewport->GetBox().GetSize(Rml::BoxArea::Content);
		const auto cp=caret->GetAbsoluteOffset(Rml::BoxArea::Border),cs=caret->GetBox().GetSize(Rml::BoxArea::Border);
		return Same(baseline.x,entry.baselineX) && Same(baseline.y,entry.baselineY) &&
			Same(vp.x,entry.localViewport.x) && Same(vp.y,entry.localViewport.y) && Same(vs.x,entry.localViewport.width) && Same(vs.y,entry.localViewport.height) &&
			Same(cp.x,entry.localCaret.x) && Same(cp.y,entry.localCaret.y) && Same(cs.x,entry.localCaret.width) && Same(cs.y,entry.localCaret.height);
	}
	float Length(const std::string& id,const std::string& key,float ratio,float reference,float fallback) const {
		const auto& properties=Authored(id); const auto found=properties.find(key);
		if (found==properties.end() || found->second.type!=ValueType::Length) return fallback;
		const auto& value=found->second;
		if (value.unit=="em") {
			const auto* element=Element(id);
			return element ? static_cast<float>(value.data[0])*element->GetComputedValues().font_size() : fallback;
		}
		return static_cast<float>(value.data[0])*(value.unit=="dp" ? ratio : value.unit=="%" ? reference*.01f : 1.f);
	}
	bool Rectangle(const Entry& entry,const std::string& id,float x,float y,float width,float height) {
		return Rectangle(entry,Element(id),x,y,width,height);
	}
	bool Rectangle(const Entry& entry,Rml::Element* element,float x,float y,float width,float height) {
		auto* viewport=Element(entry.spec.viewport);
		if (!element || !viewport) return false;
		const auto paddingOrigin=viewport->GetAbsoluteOffset(Rml::BoxArea::Padding);
		const auto& box=element->GetBox();
		const auto frame=box.GetFrameSize(Rml::BoxArea::Border)+box.GetFrameSize(Rml::BoxArea::Padding);
		const float left=x-paddingOrigin.x+viewport->GetScrollLeft()-box.GetEdge(Rml::BoxArea::Margin,Rml::BoxEdge::Left);
		const float top=y-paddingOrigin.y+viewport->GetScrollTop()-box.GetEdge(Rml::BoxArea::Margin,Rml::BoxEdge::Top);
		const bool borderBox=element->GetComputedValues().box_sizing()==Rml::Style::BoxSizing::BorderBox;
		bool changed=Property(element,"left",Pixels(left)); changed|=Property(element,"top",Pixels(top));
		changed|=Property(element,"width",Pixels(std::max(0.f,width-(borderBox ? 0.f : frame.x))));
		changed|=Property(element,"height",Pixels(std::max(0.f,height-(borderBox ? 0.f : frame.y)))); return changed;
	}

	// Build the shared derived Quake 4 Color Editor popover attached directly to `document`.
	bool EnsureColorEditorUi(bool& changed) {
		if (colorUi.root) return true;
		if (!document) return false;
		auto makeEl = [](Rml::Element& parent, const char* tag) -> Rml::Element* {
			auto el = Rml::Factory::InstanceElement(&parent, tag, tag, Rml::XMLAttributes());
			if (!el) return nullptr;
			return parent.AppendChild(std::move(el));
		};
		auto* root = makeEl(*document, "q4-node");
		if (!root) return false;
		colorUi.root = root->GetObserverPtr();
		Property(root, "position", "absolute");
		Property(root, "z-index", "1000100");
		Property(root, "display", "none");
		Property(root, "box-sizing", "border-box");

		// Chamfered 45-degree Quake 4 instrument card frame.
		if (auto* frame = makeEl(*root, "q4-vector")) {
			colorUi.frame = frame->GetObserverPtr();
			Property(frame, "position", "absolute");
			Property(frame, "left", "0px");
			Property(frame, "top", "0px");
			Property(frame, "pointer-events", "none");
			if (host && statistics) {
				Node cardNode;
				cardNode.type = "vector";
				cardNode.paths.push_back(ChamferedCardPath("card", 10.0, 3.0,
					{0.025, 0.032, 0.022, 0.96}, {0.627, 0.627, 0.251, 0.95}, 1.5));
				static_cast<VectorElement*>(frame)->Configure(cardNode, *host, *statistics);
			} else {
				Property(frame, "background-color", "rgba(6,8,6,245)");
				Property(frame, "border-width", "1px");
				Property(frame, "border-color", "rgba(160,160,64,240)");
			}
		}

		// Header corner triangle marker.
		if (auto* marker = makeEl(*root, "q4-vector")) {
			colorUi.marker = marker->GetObserverPtr();
			Property(marker, "position", "absolute");
			Property(marker, "pointer-events", "none");
			if (host && statistics) {
				Node markNode;
				markNode.type = "vector";
				markNode.paths.push_back(CornerMarkerPath());
				static_cast<VectorElement*>(marker)->Configure(markNode, *host, *statistics);
			} else {
				Property(marker, "background-color", "rgba(227,137,0,255)");
			}
		}

		auto makeLabel = [&](Rml::Element& parent, const char* family) -> Rml::Element* {
			auto* el = makeEl(parent, "q4-node");
			if (!el) return nullptr;
			if (auto* vec = dynamic_cast<VectorElement*>(el)) vec->SetLiteralText(true);
			Property(el, "position", "absolute");
			Property(el, "font-family", family);
			Property(el, "white-space", "nowrap");
			Property(el, "overflow-x", "hidden");
			Property(el, "overflow-y", "hidden");
			Property(el, "pointer-events", "none");
			return el;
		};

		if (auto* title = makeLabel(*root, "lowpixel")) colorUi.title = title->GetObserverPtr();
		if (auto* chip = makeEl(*root, "q4-node")) {
			colorUi.activeChip = chip->GetObserverPtr();
			Property(chip, "position", "absolute");
			Property(chip, "box-sizing", "border-box");
			Property(chip, "border-width", "1px");
			Property(chip, "border-color", "rgba(255,255,255,210)");
			Property(chip, "pointer-events", "none");
		}
		if (auto* mode = makeLabel(*root, "lowpixel")) colorUi.modeLabel = mode->GetObserverPtr();
		if (auto* budget = makeLabel(*root, "profont")) {
			colorUi.budgetLabel = budget->GetObserverPtr();
			Property(budget, "text-align", "right");
		}

		// Micro byte-budget fill bar.
		if (auto* track = makeEl(*root, "q4-node")) {
			colorUi.barTrack = track->GetObserverPtr();
			Property(track, "position", "absolute");
			Property(track, "background-color", "rgba(9,12,8,240)");
			Property(track, "border-width", "1px");
			Property(track, "border-color", "rgba(98,105,52,120)");
			Property(track, "box-sizing", "border-box");
			Property(track, "pointer-events", "none");
			if (auto* delta = makeEl(*track, "q4-node")) {
				colorUi.barDelta = delta->GetObserverPtr();
				Property(delta, "position", "absolute");
				Property(delta, "left", "0px");
				Property(delta, "top", "0px");
				Property(delta, "pointer-events", "none");
			}
			if (auto* fill = makeEl(*track, "q4-node")) {
				colorUi.barFill = fill->GetObserverPtr();
				Property(fill, "position", "absolute");
				Property(fill, "left", "0px");
				Property(fill, "top", "0px");
				Property(fill, "pointer-events", "none");
			}
		}

		// Recessed inset trough for the 2x13 QL rainbow swatch matrix.
		if (auto* box = makeEl(*root, "q4-node")) {
			colorUi.matrixBox = box->GetObserverPtr();
			Property(box, "position", "absolute");
			Property(box, "background-color", "rgba(9,12,8,235)");
			Property(box, "border-width", "1px");
			Property(box, "border-color", "rgba(98,105,52,140)");
			Property(box, "box-sizing", "border-box");
		}
		const auto& palette = RainbowPalette();
		for (int i = 0; i < kRainbowColorCount; ++i) {
			auto* swatch = makeEl(*root, "q4-node");
			if (!swatch) continue;
			colorUi.swatches[i] = swatch->GetObserverPtr();
			Property(swatch, "position", "absolute");
			Property(swatch, "box-sizing", "border-box");
			Property(swatch, "border-width", "1px");
			Property(swatch, "border-color", "rgba(18,22,16,220)");
			Property(swatch, "background-color", RgbCss(palette[i], 255));
			if (auto* inner = makeEl(*swatch, "q4-node")) {
				colorUi.swatchInner[i] = inner->GetObserverPtr();
				Property(inner, "position", "absolute");
				Property(inner, "pointer-events", "none");
				Property(inner, "display", "none");
			}
		}

		// Five tactical action buttons: DEFAULT, GRADIENT, ALL, CLEAR, DONE.
		for (int i = 0; i < ColorEditorUi::kActionCount; ++i) {
			auto* btn = makeEl(*root, "q4-node");
			if (!btn) continue;
			colorUi.actions[i] = btn->GetObserverPtr();
			Property(btn, "position", "absolute");
			Property(btn, "box-sizing", "border-box");
			Property(btn, "border-width", "1px");
			if (auto* lbl = makeLabel(*btn, "lowpixel")) {
				colorUi.actionLabels[i] = lbl->GetObserverPtr();
				Property(lbl, "left", "0px");
				Property(lbl, "top", "0px");
				Property(lbl, "text-align", "center");
			}
		}
		changed = true;
		return true;
	}

	void HideColorEditor(bool& changed) {
		colorUi.open = false;
		colorUi.activeControl.clear();
		colorUi.activeIdentity = {};
		colorUi.hover = {};
		colorUi.pressed = {};
		if (auto* root = colorUi.root.get()) {
			changed |= Property(root, "display", "none");
		}
	}

	bool PaintColorEditor(const std::string& controlId, const Entry& entry, const NumberEditView& edit,
		const std::string& rawText, float ratio, float textScale, bool& changed) {
		if (!EnsureColorEditorUi(changed)) return false;
		auto* root = colorUi.root.get();
		auto* viewport = Element(entry.spec.viewport);
		if (!root || !viewport) return false;

		colorUi.open = true;
		colorUi.activeControl = controlId;
		colorUi.activeIdentity = edit.identity;
		if (colorUi.hover.control != controlId) colorUi.hover = {};
		if (colorUi.pressed.control != controlId) colorUi.pressed = {};

		const ColoredString& parsed = entry.colorParsed;
		const std::size_t visA = MapRawToVisibleOffset(parsed, edit.state.anchor);
		const std::size_t visC = MapRawToVisibleOffset(parsed, edit.state.caret);
		const bool hasSel = visA != visC;
		const std::size_t maxBytes = entry.spec.maxBytes;
		const std::size_t usedBytes = rawText.size();
		const int nextGradPreset = edit.lastWasGradient ? edit.gradientPreset : -1;

		// Recompute budget feasibility only when text, selection, limit, or gradient preset changed.
		if (!colorUi.feasibilityValid || colorUi.cachedRawText != rawText ||
			colorUi.cachedVisA != visA || colorUi.cachedVisC != visC ||
			colorUi.cachedMaxBytes != maxBytes || colorUi.cachedGradPreset != nextGradPreset) {
			colorUi.feasibilityValid = true;
			colorUi.cachedRawText = rawText;
			colorUi.cachedVisA = visA;
			colorUi.cachedVisC = visC;
			colorUi.cachedMaxBytes = maxBytes;
			colorUi.cachedGradPreset = nextGradPreset;
			for (int i = 0; i < kRainbowColorCount; ++i) {
				if (!hasSel) {
					colorUi.swatchFits[i] = true;
					colorUi.swatchNeeded[i] = usedBytes;
				} else {
					std::string dummy;
					std::size_t needed = usedBytes;
					colorUi.swatchFits[i] = PaintVisibleRange(rawText, visA, visC, ColorPaint::Rainbow(i), maxBytes, dummy, needed);
					colorUi.swatchNeeded[i] = needed;
				}
			}
			if (!hasSel) {
				colorUi.defaultFits = true;
				colorUi.defaultNeeded = usedBytes;
			} else {
				std::string dummy;
				std::size_t needed = usedBytes;
				colorUi.defaultFits = PaintVisibleRange(rawText, visA, visC, ColorPaint::Default(), maxBytes, dummy, needed);
				colorUi.defaultNeeded = needed;
			}
			{
				std::string dummy;
				std::size_t needed = usedBytes;
				const std::size_t gLo = hasSel ? std::min(visA, visC) : 0;
				const std::size_t gHi = hasSel ? std::max(visA, visC) : parsed.visible.size();
				bool hasNonSpace = false;
				for (const auto& ch : parsed.chars) {
					if (ch.visEnd <= gLo || ch.visStart >= gHi) continue;
					if (ch.utf8 != " " && ch.utf8 != "\t" && ch.utf8 != "\n" && ch.utf8 != "\r") {
						hasNonSpace = true;
						break;
					}
				}
				colorUi.gradientFits = hasNonSpace && ApplyGradientVisibleRange(rawText, visA, visC, nextGradPreset, maxBytes, dummy, needed);
				colorUi.gradientNeeded = hasNonSpace ? needed : usedBytes;
			}
			colorUi.clearEnabled = HasColorEscapes(rawText);
			colorUi.clearNeeded = parsed.visible.size();
		}

		// Determine currently active color highlight (uniform selection or typing brush).
		std::optional<ColorPaint> activePaint;
		if (!hasSel) {
			activePaint = edit.brushExplicit ? edit.activeBrush : InheritedPaintAt(parsed, visC);
		} else {
			const std::size_t lo = std::min(visA, visC), hi = std::max(visA, visC);
			bool sawInk = false, uniform = true;
			ColorPaint first = ColorPaint::Default();
			for (const auto& ch : parsed.chars) {
				if (ch.visEnd <= lo || ch.visStart >= hi) continue;
				if (ch.utf8 == " " || ch.utf8 == "\t") continue;
				if (!sawInk) { first = ch.paint; sawInk = true; }
				else if (ch.paint != first) { uniform = false; break; }
			}
			if (sawInk && uniform) activePaint = first;
		}
		const int activeSwatch = activePaint ? activePaint->NearestRainbowIndex() : -1;
		const bool activeIsDefault = activePaint && activePaint->IsDefault();

		// Live preview color & byte projection based on current hover (resolved before sizing so header/buttons never clip).
		ColorRgb defaultColor;
		std::uint8_t defaultAlpha = 255;
		DefaultTextColor(entry.spec.text, defaultColor, defaultAlpha);

		ColorRgb chipColor = activePaint ? activePaint->Resolve(defaultColor) : defaultColor;
		// Overflow styling marks only a byte-budget refusal. An edit is also refused
		// when its result would not read back as the same visible text.
		bool hoveredOverflow = false;
		bool showProjection = false;
		std::size_t projectedBytes = usedBytes;
		if (colorUi.hover.kind == ColorEditorHit::Kind::Swatch && colorUi.hover.swatch >= 0 && colorUi.hover.swatch < kRainbowColorCount) {
			chipColor = RainbowColor(colorUi.hover.swatch);
			if (hasSel) {
				projectedBytes = colorUi.swatchNeeded[colorUi.hover.swatch];
				showProjection = projectedBytes != usedBytes || !colorUi.swatchFits[colorUi.hover.swatch];
				hoveredOverflow = projectedBytes > maxBytes;
			} else {
				const ColorPaint inherited = InheritedPaintAt(parsed, visC);
				const bool needsEscape = ColorPaint::Rainbow(colorUi.hover.swatch) != inherited;
				const std::size_t minNext = usedBytes + (needsEscape ? 3 : 1);
				if (minNext > maxBytes) {
					projectedBytes = minNext;
					showProjection = true;
					hoveredOverflow = true;
				}
			}
		} else if (colorUi.hover.kind == ColorEditorHit::Kind::Default) {
			chipColor = defaultColor;
			if (hasSel) {
				projectedBytes = colorUi.defaultNeeded;
				showProjection = projectedBytes != usedBytes || !colorUi.defaultFits;
				hoveredOverflow = projectedBytes > maxBytes;
			} else {
				const ColorPaint inherited = InheritedPaintAt(parsed, visC);
				const bool needsEscape = !inherited.IsDefault();
				const std::size_t minNext = usedBytes + (needsEscape ? 3 : 1);
				if (minNext > maxBytes) {
					projectedBytes = minNext;
					showProjection = true;
					hoveredOverflow = true;
				}
			}
		} else if (colorUi.hover.kind == ColorEditorHit::Kind::Gradient) {
			projectedBytes = colorUi.gradientNeeded;
			showProjection = projectedBytes != usedBytes || !colorUi.gradientFits;
			hoveredOverflow = projectedBytes > maxBytes;
		} else if (colorUi.hover.kind == ColorEditorHit::Kind::Clear && colorUi.clearEnabled) {
			chipColor = defaultColor;
			projectedBytes = colorUi.clearNeeded;
			showProjection = projectedBytes != usedBytes;
		}

		// Resolve all localized labels upfront and measure them for 12-language fit.
		const std::string titleStr = Label("#str_234140", "TEXT COLOR");
		const std::string modeStr = hoveredOverflow
			? Label("#str_234148", "LIMIT")
			: (hasSel ? Label("#str_234141", "SELECTION") : Label("#str_234142", "NEXT CHAR"));
		char budgetBuf[64];
		if (showProjection) {
			std::snprintf(budgetBuf, sizeof(budgetBuf), "%zu>%zu/%zu", usedBytes, projectedBytes, maxBytes);
		} else {
			std::snprintf(budgetBuf, sizeof(budgetBuf), "%zu/%zu", usedBytes, maxBytes);
		}
		struct ActionDef {
			ColorEditorHit::Kind kind;
			const char* key;
			const char* fallback;
			bool enabled;
			bool accent;
			bool primary;
		};
		const std::array<ActionDef, ColorEditorUi::kActionCount> defs{{
			{ColorEditorHit::Kind::Default,   "#str_234143", "DEFAULT",  colorUi.defaultFits, activeIsDefault, false},
			{ColorEditorHit::Kind::Gradient,  "#str_234144", "GRADIENT", colorUi.gradientFits, false, false},
			{ColorEditorHit::Kind::SelectAll, "#str_234145", "ALL",      !parsed.visible.empty(), false, false},
			{ColorEditorHit::Kind::Clear,     "#str_234146", "CLEAR",    colorUi.clearEnabled, false, false},
			{ColorEditorHit::Kind::Done,      "#str_234147", "DONE",     true, false, true},
		}};
		std::array<std::string, ColorEditorUi::kActionCount> actionText;
		for (int i = 0; i < ColorEditorUi::kActionCount; ++i) {
			actionText[i] = Label(defs[i].key, defs[i].fallback);
		}

		const auto measureDp = [&](Rml::Element* el, const std::string& text, float fontDp) -> float {
			std::size_t scalars = 0;
			for (unsigned char c : text) {
				if ((c & 0xc0u) != 0x80u) ++scalars;
			}
			float est = static_cast<float>(scalars) * fontDp * 0.74f;
			if (el && ratio > 0.01f) {
				if (const auto fh = el->GetFontFaceHandle()) {
					if (auto* fe = Rml::GetFontEngineInterface()) {
						const auto& computed = el->GetComputedValues();
						const Rml::TextShapingContext shaping{computed.language(), computed.direction(), computed.font_kerning(), computed.letter_spacing()};
						const float px = static_cast<float>(fe->GetStringWidth(fh, Rml::StringView(text), shaping));
						if (px > 0.f) {
							const float curPx = computed.font_size();
							const float scale = (curPx > 1.f) ? (fontDp / curPx) : (1.f / ratio);
							est = std::max(est * 0.85f, px * scale);
						}
					}
				}
			}
			return est;
		};

		// Responsive physical geometry: compact 2x13 desktop instrument with dynamic 12-language width;
		// spacious 4x7 swatches + 2-row 40 dp touch buttons on touch devices; honors textScale & safeH.
		const float safeW = std::max(240.f, static_cast<float>(viewWidth) - safeLeft - safeRight - 16.f * ratio);
		const float safeH = std::max(140.f, static_cast<float>(viewHeight) - safeTop - safeBottom - 16.f * ratio);
		const float ts = std::isfinite(textScale) ? std::clamp(textScale, 1.f, 1.5f) : 1.f;
		const float padDp = 10.f;
		const float matrixPadDp = touchMode ? 5.f : 4.f;
		const int gridCols = touchMode ? 7 : 13;
		const int gridRows = touchMode ? 4 : 2;
		const float chipWdp = touchMode ? 42.f : 22.f;
		const float chipHdp = touchMode ? 38.f : 20.f;
		const float chipGapDp = touchMode ? 4.f : 2.f;
		const float matrixInnerW = static_cast<float>(gridCols) * chipWdp + static_cast<float>(gridCols - 1) * chipGapDp;

		const float titleFontDp = (touchMode ? 13.f : 12.f) * ts;
		const float modeFontDp = (touchMode ? 12.f : 11.f) * ts;
		const float budgetFontDp = (touchMode ? 13.f : 12.f) * ts;
		const float actionFontDp = (touchMode ? 13.f : 11.f) * ts;
		const float titleWdp = std::max(84.f, std::ceil(measureDp(colorUi.title.get(), titleStr, titleFontDp) + 6.f));
		const float modeWdp = std::max(64.f, std::ceil(measureDp(colorUi.modeLabel.get(), modeStr, modeFontDp) + 6.f));
		const float budgetWdp = std::max(64.f, std::ceil(measureDp(colorUi.budgetLabel.get(), budgetBuf, budgetFontDp) + 8.f));
		const float headerNeedDp = 2.f * padDp + 11.f + titleWdp + 6.f + 10.f + 6.f + modeWdp + 8.f + budgetWdp + 4.f;

		std::array<float, ColorEditorUi::kActionCount> btnNeedDp{};
		for (int i = 0; i < ColorEditorUi::kActionCount; ++i) {
			btnNeedDp[i] = std::max(touchMode ? 76.f : 44.f, std::ceil(measureDp(colorUi.actionLabels[i].get(), actionText[i], actionFontDp) + 14.f));
		}
		const float btnGapDp = touchMode ? 6.f : 4.f;
		float singleRowActionsDp = btnGapDp * static_cast<float>(ColorEditorUi::kActionCount - 1);
		for (float w : btnNeedDp) singleRowActionsDp += w;
		const float twoRowActionsDp = std::max(
			btnNeedDp[0] + btnNeedDp[1] + btnNeedDp[2] + 2.f * btnGapDp,
			btnNeedDp[3] + btnNeedDp[4] + btnGapDp);
		const bool twoRowActions = touchMode || ((2.f * padDp + singleRowActionsDp) * ratio > safeW);
		const float actionsNeedDp = 2.f * padDp + (twoRowActions ? twoRowActionsDp : singleRowActionsDp);
		const float desiredWdp = std::max({
			touchMode ? 336.f : 352.f,
			matrixInnerW + 2.f * (padDp + matrixPadDp),
			headerNeedDp,
			actionsNeedDp,
		});
		const float headerHdp = std::max(touchMode ? 26.f : 24.f, std::ceil(titleFontDp + 10.f));
		const float barTopDp = headerHdp + 4.f;
		const float matrixTopDp = barTopDp + 8.f;
		const float matrixHdp = static_cast<float>(gridRows) * chipHdp + static_cast<float>(gridRows - 1) * chipGapDp + 2.f * matrixPadDp;
		const float actionHdp = std::max(touchMode ? 40.f : 26.f, std::ceil(actionFontDp + (touchMode ? 22.f : 14.f)));
		const float actionRowGapDp = 6.f;
		const float actionsTotalHdp = twoRowActions ? (2.f * actionHdp + actionRowGapDp) : actionHdp;
		const float desiredHdp = matrixTopDp + matrixHdp + (touchMode ? 9.f : 7.f) + actionsTotalHdp + 9.f;
		const float effRatio = std::min({ratio, safeW / desiredWdp, safeH / desiredHdp});
		const auto dp = [&](float v) { return std::round(v * effRatio); };
		const float panelW = std::round(desiredWdp * effRatio);

		const float headerH = dp(headerHdp);
		const float barTop = dp(barTopDp);
		const float barH = std::max(3.f, dp(4.f));
		const float matrixTop = dp(matrixTopDp);
		const float chipWpx = dp(chipWdp);
		const float chipHpx = dp(chipHdp);
		const float gapPx = std::max(1.f, dp(chipGapDp));
		const float matrixPadPx = dp(matrixPadDp);
		const float matrixH = static_cast<float>(gridRows) * chipHpx + static_cast<float>(gridRows - 1) * gapPx + 2.f * matrixPadPx;
		const float actionsTop = matrixTop + matrixH + dp(touchMode ? 9.f : 7.f);
		const float actionH = dp(actionHdp);
		const float actionRowGap = dp(actionRowGapDp);
		const float actionsTotalH = twoRowActions ? (2.f * actionH + actionRowGap) : actionH;
		const float panelH = actionsTop + actionsTotalH + dp(9.f);

		// Place relative to the textbox viewport via shared PopupPlacement.
		Rml::Rectanglef anchorRect;
		if (!Rml::ElementUtilities::GetBoundingBox(anchorRect, viewport, Rml::BoxArea::Border)) return false;
		const double leftBound = static_cast<double>(safeLeft);
		const double topBound = static_cast<double>(safeTop);
		const double rightBound = std::max(leftBound + 64.0, static_cast<double>(viewWidth) - static_cast<double>(safeRight));
		const double bottomBound = std::max(topBound + 64.0, static_cast<double>(viewHeight) - static_cast<double>(safeBottom));
		const std::array<PopupPoint, 4> bounds{{
			{leftBound, topBound}, {rightBound, topBound}, {rightBound, bottomBound}, {leftBound, bottomBound}
		}};
		PopupRegion region;
		PopupPlacement placement;
		const PopupRect viewRect{leftBound, topBound, rightBound - leftBound, bottomBound - topBound};
		const PopupRect anchorBox{anchorRect.Left(), anchorRect.Top() - dp(4.f), anchorRect.Width(), anchorRect.Height() + dp(8.f)};
		float x = static_cast<float>(leftBound + dp(8.f));
		float y = static_cast<float>(topBound + dp(8.f));
		if (MeasurePopupRegion(bounds, viewRect, dp(6.f), region) &&
			PlacePopup(region, anchorBox, panelW, panelW, panelH, panelH, placement)) {
			x = static_cast<float>(std::round(placement.rectangle.x));
			y = static_cast<float>(std::round(placement.rectangle.y));
		} else {
			x = std::clamp(std::round(anchorRect.Left()), static_cast<float>(leftBound + dp(6.f)),
				std::max(static_cast<float>(leftBound + dp(6.f)), static_cast<float>(rightBound - panelW - dp(6.f))));
			y = std::clamp(std::round(anchorRect.Bottom() + dp(6.f)), static_cast<float>(topBound + dp(6.f)),
				std::max(static_cast<float>(topBound + dp(6.f)), static_cast<float>(bottomBound - panelH - dp(6.f))));
		}

		changed |= Property(root, "display", "block");
		changed |= Property(root, "left", Pixels(x));
		changed |= Property(root, "top", Pixels(y));
		changed |= Property(root, "width", Pixels(panelW));
		changed |= Property(root, "height", Pixels(panelH));
		if (auto* frame = colorUi.frame.get()) {
			changed |= Property(frame, "width", Pixels(panelW));
			changed |= Property(frame, "height", Pixels(panelH));
		}

		const float padX = dp(padDp);
		const float innerW = panelW - 2.f * padX;

		// Header row: corner marker + title + active/hover chip + mode + byte telemetry.
		if (auto* marker = colorUi.marker.get()) {
			const float m = std::max(5.f, dp(7.f));
			changed |= Property(marker, "left", Pixels(padX));
			changed |= Property(marker, "top", Pixels(dp(touchMode ? 10.f : 9.f)));
			changed |= Property(marker, "width", Pixels(m));
			changed |= Property(marker, "height", Pixels(m));
		}
		const float titleX = padX + dp(11.f);
		const float titleWpx = dp(titleWdp);
		if (auto* title = colorUi.title.get()) {
			changed |= Property(title, "left", Pixels(titleX));
			changed |= Property(title, "top", Pixels(dp(4.f)));
			changed |= Property(title, "width", Pixels(titleWpx));
			changed |= Property(title, "height", Pixels(headerH));
			changed |= Property(title, "font-size", Pixels(std::max(8.f, dp(titleFontDp))));
			changed |= Property(title, "line-height", Pixels(headerH));
			changed |= Property(title, "color", "rgba(220,226,200,235)");
			changed |= Text(title, titleStr);
		}
		const float chipSz = std::max(8.f, dp(10.f));
		const float chipX = titleX + titleWpx + dp(6.f);
		if (auto* chip = colorUi.activeChip.get()) {
			changed |= Property(chip, "left", Pixels(chipX));
			changed |= Property(chip, "top", Pixels(dp(4.f) + std::round((headerH - chipSz) * 0.5f)));
			changed |= Property(chip, "width", Pixels(chipSz));
			changed |= Property(chip, "height", Pixels(chipSz));
			changed |= Property(chip, "background-color", RgbCss(chipColor, 255));
		}
		const float budgetWpx = dp(budgetWdp);
		const float budgetX = panelW - padX - budgetWpx - dp(4.f);
		const float modeX = chipX + chipSz + dp(6.f);
		const float modeWpx = std::max(dp(48.f), budgetX - modeX - dp(6.f));
		if (auto* mode = colorUi.modeLabel.get()) {
			const char* modeColor = hoveredOverflow ? "rgba(228,109,86,255)" :
				(hasSel ? "rgba(255,190,35,245)" : "rgba(181,199,132,235)");
			changed |= Property(mode, "left", Pixels(modeX));
			changed |= Property(mode, "top", Pixels(dp(4.f)));
			changed |= Property(mode, "width", Pixels(modeWpx));
			changed |= Property(mode, "height", Pixels(headerH));
			changed |= Property(mode, "font-size", Pixels(std::max(8.f, dp(modeFontDp))));
			changed |= Property(mode, "line-height", Pixels(headerH));
			changed |= Property(mode, "color", modeColor);
			changed |= Text(mode, modeStr);
		}
		if (auto* budget = colorUi.budgetLabel.get()) {
			const double frac = maxBytes > 0 ? static_cast<double>(showProjection ? projectedBytes : usedBytes) / static_cast<double>(maxBytes) : 1.0;
			const char* bColor = (hoveredOverflow || frac >= 1.0) ? "rgba(228,109,86,255)" :
				(frac >= 0.85 || (showProjection && projectedBytes > usedBytes)) ? "rgba(227,137,0,255)" : "rgba(181,199,132,230)";
			changed |= Property(budget, "left", Pixels(budgetX));
			changed |= Property(budget, "top", Pixels(dp(4.f)));
			changed |= Property(budget, "width", Pixels(budgetWpx));
			changed |= Property(budget, "height", Pixels(headerH));
			changed |= Property(budget, "font-size", Pixels(std::max(8.f, dp(budgetFontDp))));
			changed |= Property(budget, "line-height", Pixels(headerH));
			changed |= Property(budget, "color", bColor);
			changed |= Text(budget, budgetBuf);
		}

		// Micro byte-budget bar.
		if (auto* track = colorUi.barTrack.get()) {
			changed |= Property(track, "left", Pixels(padX));
			changed |= Property(track, "top", Pixels(barTop));
			changed |= Property(track, "width", Pixels(innerW));
			changed |= Property(track, "height", Pixels(barH));
			const float trackInnerW = std::max(0.f, innerW - 2.f);
			const float trackInnerH = std::max(1.f, barH - 2.f);
			const float curFrac = maxBytes > 0 ? std::clamp(static_cast<float>(usedBytes) / static_cast<float>(maxBytes), 0.f, 1.f) : 1.f;
			const float projFrac = maxBytes > 0 ? std::clamp(static_cast<float>(projectedBytes) / static_cast<float>(maxBytes), 0.f, 1.f) : 1.f;
			if (auto* fill = colorUi.barFill.get()) {
				const char* fillCol = curFrac >= 1.f ? "rgba(228,109,86,245)" :
					(curFrac >= 0.85f ? "rgba(227,137,0,240)" : "rgba(139,150,75,235)");
				changed |= Property(fill, "width", Pixels(std::round(trackInnerW * curFrac)));
				changed |= Property(fill, "height", Pixels(trackInnerH));
				changed |= Property(fill, "background-color", fillCol);
			}
			if (auto* delta = colorUi.barDelta.get()) {
				changed |= Property(delta, "display", showProjection ? "block" : "none");
				if (showProjection) {
					changed |= Property(delta, "width", Pixels(std::round(trackInnerW * projFrac)));
					changed |= Property(delta, "height", Pixels(trackInnerH));
					changed |= Property(delta, "background-color",
						hoveredOverflow ? "rgba(228,109,86,210)" : "rgba(255,190,35,175)");
				}
			}
		}

		// 26-color QL rainbow swatch matrix (2x13 desktop, 4x7 spacious touch).
		const float matrixX = padX;
		if (auto* box = colorUi.matrixBox.get()) {
			changed |= Property(box, "left", Pixels(matrixX));
			changed |= Property(box, "top", Pixels(matrixTop));
			changed |= Property(box, "width", Pixels(innerW));
			changed |= Property(box, "height", Pixels(matrixH));
		}
		const float startY = matrixTop + matrixPadPx;
		const auto& palette = RainbowPalette();
		for (int i = 0; i < kRainbowColorCount; ++i) {
			auto* swatch = colorUi.swatches[i].get();
			if (!swatch) continue;
			const int row = i / gridCols;
			const int col = i % gridCols;
			const int rowCount = std::min(gridCols, kRainbowColorCount - row * gridCols);
			const float rowW = static_cast<float>(rowCount) * chipWpx + static_cast<float>(rowCount - 1) * gapPx;
			const float rowStartX = matrixX + std::floor((innerW - rowW) * 0.5f);
			const float sx = rowStartX + static_cast<float>(col) * (chipWpx + gapPx);
			const float sy = startY + static_cast<float>(row) * (chipHpx + gapPx);
			const bool fits = colorUi.swatchFits[i];
			const bool hovered = colorUi.hover.kind == ColorEditorHit::Kind::Swatch && colorUi.hover.swatch == i;
			const bool pressed = colorUi.pressed.kind == ColorEditorHit::Kind::Swatch && colorUi.pressed.swatch == i;
			const bool active = i == activeSwatch;
			changed |= Property(swatch, "left", Pixels(sx));
			changed |= Property(swatch, "top", Pixels(sy));
			changed |= Property(swatch, "width", Pixels(chipWpx));
			changed |= Property(swatch, "height", Pixels(chipHpx));
			changed |= Property(swatch, "background-color", RgbCss(palette[i], fits ? 255 : 70));
			const char* borderCol = !fits ? (hovered ? "rgba(228,109,86,220)" : "rgba(55,58,48,140)") :
				pressed ? "rgba(255,255,255,255)" :
				hovered ? "rgba(227,137,0,255)" :
				active ? "rgba(255,255,255,245)" : "rgba(18,22,16,220)";
			const char* borderW = (hovered || active || pressed) ? "2px" : "1px";
			changed |= Property(swatch, "border-width", borderW);
			changed |= Property(swatch, "border-color", borderCol);
			if (auto* inner = colorUi.swatchInner[i].get()) {
				changed |= Property(inner, "display", active ? "block" : "none");
				if (active) {
					const float dot = std::max(4.f, dp(touchMode ? 6.f : 4.f));
					const float insetX = std::floor((chipWpx - 4.f - dot) * 0.5f);
					const float insetY = std::floor((chipHpx - 4.f - dot) * 0.5f);
					// Dark dot on very light swatches (yellow/green/cyan/white), bright dot on dark hues.
					const int luma = (int(palette[i].r) * 299 + int(palette[i].g) * 587 + int(palette[i].b) * 114) / 1000;
					changed |= Property(inner, "left", Pixels(std::max(1.f, insetX)));
					changed |= Property(inner, "top", Pixels(std::max(1.f, insetY)));
					changed |= Property(inner, "width", Pixels(dot));
					changed |= Property(inner, "height", Pixels(dot));
					changed |= Property(inner, "background-color", luma > 155 ? "rgba(10,12,8,235)" : "rgba(255,255,255,245)");
				}
			}
		}

		// Action buttons: DEFAULT, GRADIENT, ALL, CLEAR, DONE (1 row desktop, 2 spacious rows touch).
		const float btnGap = dp(btnGapDp);
		const auto layoutActionRow = [&](int startIdx, int count, float rowY) {
			float totalNeed = 0.f;
			for (int k = 0; k < count; ++k) totalNeed += btnNeedDp[startIdx + k];
			const float availBtnW = innerW - btnGap * static_cast<float>(count - 1);
			float bx = padX;
			for (int k = 0; k < count; ++k) {
				const int i = startIdx + k;
				auto* btn = colorUi.actions[i].get();
				auto* lbl = colorUi.actionLabels[i].get();
				const auto& d = defs[i];
				const float bw = (k + 1 == count)
					? std::max(20.f, padX + innerW - bx)
					: std::round(availBtnW * (btnNeedDp[i] / std::max(1.f, totalNeed)));
				const bool hovered = colorUi.hover.kind == d.kind;
				const bool pressed = colorUi.pressed.kind == d.kind;
				if (btn) {
					const char* bg = !d.enabled ? "rgba(18,22,16,120)" :
						pressed ? "rgba(227,137,0,175)" :
						hovered ? "rgba(227,137,0,90)" :
						d.primary ? "rgba(139,150,75,78)" :
						d.accent ? "rgba(160,160,64,55)" : "rgba(139,150,75,30)";
					const char* border = !d.enabled ? "rgba(98,105,52,70)" :
						(hovered || pressed) ? "rgba(227,137,0,255)" :
						d.primary ? "rgba(160,160,64,225)" :
						d.accent ? "rgba(255,190,35,215)" : "rgba(139,150,75,130)";
					changed |= Property(btn, "left", Pixels(bx));
					changed |= Property(btn, "top", Pixels(rowY));
					changed |= Property(btn, "width", Pixels(bw));
					changed |= Property(btn, "height", Pixels(actionH));
					changed |= Property(btn, "background-color", bg);
					changed |= Property(btn, "border-color", border);
				}
				if (lbl) {
					const char* textCol = !d.enabled ? "rgba(140,148,122,110)" :
						(hovered || pressed) ? "rgba(255,255,255,255)" :
						d.primary ? "rgba(255,190,35,255)" : "rgba(232,236,218,235)";
					changed |= Property(lbl, "width", Pixels(std::max(0.f, bw - 2.f)));
					changed |= Property(lbl, "height", Pixels(std::max(0.f, actionH - 2.f)));
					changed |= Property(lbl, "font-size", Pixels(std::max(8.f, dp(actionFontDp))));
					changed |= Property(lbl, "line-height", Pixels(std::max(0.f, actionH - 2.f)));
					changed |= Property(lbl, "color", textCol);
					changed |= Text(lbl, actionText[i]);
				}
				bx += bw + btnGap;
			}
		};
		if (twoRowActions) {
			layoutActionRow(0, 3, actionsTop);
			layoutActionRow(3, 2, actionsTop + actionH + actionRowGap);
		} else {
			layoutActionRow(0, ColorEditorUi::kActionCount, actionsTop);
		}
		return true;
	}
};

NumberControlView::NumberControlView():impl(std::make_unique<Impl>()) {}
NumberControlView::~NumberControlView()=default;
void NumberControlView::Reset() { impl=std::make_unique<Impl>(); }
void NumberControlView::SetViewport(int width, int height, bool touch) {
	if (width > 0) impl->viewWidth = width;
	if (height > 0) impl->viewHeight = height;
	impl->touchMode = touch;
}
void NumberControlView::SetSafeArea(float left, float top, float right, float bottom) {
	const auto clamp0 = [](float v) { return std::isfinite(v) ? std::max(0.f, v) : 0.f; };
	impl->safeLeft = clamp0(left);
	impl->safeTop = clamp0(top);
	impl->safeRight = clamp0(right);
	impl->safeBottom = clamp0(bottom);
}
bool NumberControlView::Initialize(std::shared_ptr<const DocumentModel> model,Rml::ElementDocument& document,NumberTextRunQuery query,
	std::function<std::string(const std::string&)> translate,NumberValidationText validation,std::string& error,
	std::function<Rml::Element*(const std::string&)> find, Host* host, RuntimeStatistics* statistics) {
	Reset(); impl->document=&document; impl->documentObserver=document.GetObserverPtr(); impl->find=std::move(find); impl->query=std::move(query); impl->translate=std::move(translate); impl->validation=std::move(validation);
	impl->host = host; impl->statistics = statistics;
	impl->model=std::move(model);
	std::vector<const Node*> nodes{&impl->model->root};
	while (!nodes.empty()) {
		const auto* node=nodes.back(); nodes.pop_back();
		if (node->control) if (const auto* spec=std::get_if<NumberSpec>(&node->control->widget)) {
			if (!impl->query) { error="Number controls require the shared text-run service"; Reset(); return false; }
			for (const auto& id : {spec->viewport,spec->text,spec->selection,spec->caret,spec->composition,spec->validation}) {
				if (!impl->Element(id)) { error="Missing number part: "+id; Reset(); return false; }
				if (const auto* part = impl->model->FindNode(id)) impl->authored[part->id] = &part->properties;
			}
			auto& entry=impl->entries[node->id];
			entry.spec=*spec;
			if (auto* text=impl->Element(spec->text)) entry.textElement=text->GetObserverPtr();
		}
		for (const auto& child:node->children) nodes.push_back(&child);
	}
	error.clear(); return true;
}
bool NumberControlView::Paint(const Interaction& interaction,float ratio,double seconds,bool steadyCaret,float textScale) {
	if (!impl->document) return false;
	bool changed=false;
	if (!std::isfinite(ratio) || ratio<=0 || !std::isfinite(seconds)) {
		for (auto& item:impl->entries) changed|=impl->HideEditing(item.second);
		impl->HideColorEditor(changed);
		return changed;
	}
	std::string openColorId;
	const NumberEditView* openColorEdit = nullptr;
	std::string openColorRaw;
	for (auto& [id,entry]:impl->entries) {
		entry.geometryReady=false; entry.run.reset(); entry.maskBoundaries.clear();
		entry.colorParsed={}; entry.colorRawSize=0;
		const auto fail=[&] { changed|=impl->HideEditing(entry); };
		// A text field (role "text") reads back its string; a number its value.
		const auto view=interaction.Widget(id);
		if (!view || !(entry.spec.textField ? std::holds_alternative<std::string>(view->accepted) : std::holds_alternative<double>(view->accepted))) { fail(); continue; }
		const auto& spec=entry.spec; const auto* edit=view->number ? &*view->number : nullptr;
		const bool active=edit && edit->active && interaction.Focused()==id && interaction.CanActivate(id);
		std::string rawText,error;
		if (edit) rawText=Presented(*edit);
		else if (spec.textField) {
			rawText=std::get<std::string>(view->accepted);
			if (rawText.size()>spec.maxBytes) { fail(); continue; }
		}
		else if (!FormatTextNumber(std::get<double>(view->accepted),{spec.minimum,spec.maximum,spec.exponent,spec.integer,spec.decimals},rawText,error)) { fail(); continue; }
		// A masked field presents its mask; a colorEscapes field hides caret escapes
		// and renders colored glyphs directly over the exact measured visible run.
		const std::size_t plainSize=rawText.size();
		std::string text = rawText;
		if (spec.masked) {
			Mask mask; if (!MaskOf(rawText,mask)) { fail(); continue; }
			text=std::move(mask.text); entry.maskBoundaries=std::move(mask.boundaries);
		} else if (spec.colorEscapes) {
			entry.colorParsed = ParseColoredString(rawText);
			entry.colorRawSize = rawText.size();
			text = entry.colorParsed.visible;
		}
		const auto position=[&](std::size_t plain,float& x) {
			if (spec.masked) {
				const auto shown=MaskOffset(entry.maskBoundaries,plain);
				return shown.has_value() && entry.run->CaretPosition(*shown,x);
			}
			if (spec.colorEscapes) {
				const std::size_t vis = MapRawToVisibleOffset(entry.colorParsed, plain);
				return entry.run->CaretPosition(vis, x);
			}
			return entry.run->CaretPosition(plain,x);
		};
		const bool edited=edit && (edit->identity!=entry.identity || !impl->SamePresentation(entry,*edit));
		entry.nativePresentation=edit ? edit->nativePresentation : std::nullopt;
		entry.nativeUnsettled=edit && edit->nativeUnsettled;
		if (edited) entry.identity=edit->identity;
		if (active && (edited || !entry.wasActive)) entry.blinkEpoch=seconds;
		entry.wasActive=active;
		if (!edit) entry.identity={};
		changed|=impl->Property(spec.viewport,"overflow-x","hidden"); changed|=impl->Property(spec.viewport,"overflow-y","hidden");
		changed|=impl->Property(spec.viewport,"clip","always");
		changed|=impl->Property(spec.text,"white-space","pre"); changed|=impl->Property(spec.text,"text-align","left");
		changed|=impl->Property(spec.text,"text-transform","none");
		if (spec.colorEscapes) {
			// Monochrome #text lays out visible geometry invisibly while VectorElement draws per-glyph colors.
			changed|=impl->Property(spec.text,"color","rgba(0,0,0,0)");
		}
		for (const auto& part:{spec.text,spec.selection,spec.caret,spec.composition}) {
			changed|=impl->Property(part,"position","absolute"); changed|=impl->Property(part,"transform","none");
		}
		const bool invalid=edit && (edit->conflict || edit->status!=TextNumberStatus::Valid || view->rejected || edit->notice!=NumberEditNotice::None);
		std::string message;
		if (invalid) {
			if (edit->notice!=NumberEditNotice::None) {
				const char* key=edit->notice==NumberEditNotice::ClipboardReadFailed ? "#str_230001" :
					edit->notice==NumberEditNotice::ClipboardWriteFailed ? "#str_230002" :
					edit->notice==NumberEditNotice::ClipboardMasked ? "#str_231129" : "#str_230003";
				message=impl->translate ? impl->translate(key) : key;
			} else if (impl->validation) message=impl->validation(spec,*edit,view->rejected.has_value());
			else {
				message=impl->Authored(spec.validation).at("text").text; if (impl->translate) message=impl->translate(message);
				message=RangeText(std::move(message),spec);
			}
		}
		changed|=impl->Text(spec.validation,message); changed|=impl->Display(spec.validation,invalid);
		const bool textChanged=impl->Text(spec.text,text); changed|=textChanged;
		if (textChanged) { fail(); continue; } // Actual formatted line position follows layout.
		auto* viewport=impl->Element(spec.viewport); auto* parent=impl->Element(spec.text);
		const auto viewportSize=viewport->GetBox().GetSize(Rml::BoxArea::Content);
		if (!parent->IsVisible(true) || !std::isfinite(viewportSize.x) || !std::isfinite(viewportSize.y) || viewportSize.x<=0 || viewportSize.y<=0) {
			if (spec.colorEscapes) if (auto* vec = dynamic_cast<VectorElement*>(parent)) vec->ClearColoredTextRun();
			fail(); continue;
		}
		const float baseLeft=impl->Length(spec.text,"left",ratio,viewport->GetBox().GetSize(Rml::BoxArea::Padding).x,0);
		Rml::ElementText* ink=nullptr;
		if (parent->GetNumChildren()==1 && parent->GetChild(0)->GetTagName()=="#text") ink=static_cast<Rml::ElementText*>(parent->GetChild(0));
		auto updateColoredTextInk = [&](const std::shared_ptr<const TextRun>& measuredRun) {
			if (!spec.colorEscapes) return;
			auto* vec = dynamic_cast<VectorElement*>(parent);
			if (!vec) return;
			if (!measuredRun || measuredRun->glyphs.empty() || !ink || ink->GetLines().size() != 1) {
				vec->ClearColoredTextRun();
				return;
			}
			ColorRgb defColor;
			std::uint8_t defAlpha = 255;
			impl->DefaultTextColor(spec.text, defColor, defAlpha);
			auto rgba = BuildGlyphColors(*measuredRun, entry.colorParsed, defColor, defAlpha);
			const auto lineOffset = (ink->GetAbsoluteOffset(Rml::BoxArea::Content).Round() -
				parent->GetAbsoluteOffset(Rml::BoxArea::Content).Round()) + ink->GetLines()[0].position;
			vec->SetColoredTextRun(measuredRun, std::move(rgba), lineOffset);
		};
		if (!active) {
			entry.scroll=0; changed|=impl->Property(spec.text,"left",Pixels(baseLeft));
			if (spec.colorEscapes) {
				if (!text.empty() && ink && ink->GetLines().size()==1 && ink->GetLines()[0].text==text) {
					const auto font = ink->GetFontFaceHandle();
					const auto measured = font ? impl->query(font, text, ink->GetComputedValues().letter_spacing()) : nullptr;
					updateColoredTextInk(measured);
				} else {
					updateColoredTextInk(nullptr);
				}
			}
			fail(); continue;
		}
		if (!text.empty() && (!ink || ink->GetLines().size()!=1 || ink->GetLines()[0].text!=text)) { fail(); continue; }
		auto* typography=ink ? static_cast<Rml::Element*>(ink) : parent;
		const auto font=typography->GetFontFaceHandle(); if (!font) { fail(); continue; }
		entry.font=font; entry.letterSpacing=typography->GetComputedValues().letter_spacing();
		entry.run=impl->query(font,text,entry.letterSpacing); if (!entry.run || !entry.run->monotonicLtr || entry.run->text!=text) { fail(); continue; }
		updateColoredTextInk(entry.run);
		auto* fontEngine=Rml::GetFontEngineInterface(); if (!fontEngine) { fail(); continue; }
		const auto& metrics=fontEngine->GetFontMetrics(font);
		const auto origin=typography->GetAbsoluteOffset(Rml::BoxArea::Content).Round();
		const auto line=ink && !ink->GetLines().empty() ? ink->GetLines()[0].position :
			Rml::Vector2f(0,(typography->GetComputedValues().line_height().value-metrics.ascent-metrics.descent)*.5f+metrics.ascent);
		entry.baselineX=origin.x+line.x; entry.baselineY=origin.y+line.y;
		std::size_t caret=edit ? edit->state.caret : plainSize, anchor=edit ? edit->state.anchor : caret;
		std::size_t compositionFirst=0,compositionLast=0;
		std::vector<std::pair<float,float>> ranges;
		if (edit && edit->nativePresentation) {
			const auto& native=*edit->nativePresentation;
			if (native.compositions.size()>32 || native.text.size()>spec.maxBytes) { fail(); continue; }
			caret=native.caret; anchor=native.anchor;
			bool valid=true;
			for (const auto& [token,range]:native.compositions) {
				float first=0,last=0;
				if (!token || range.first>range.last || !position(range.first,first) || !position(range.last,last)) { valid=false; break; }
				if (range.first!=range.last) ranges.emplace_back(first,last);
			}
			if (!valid) { fail(); continue; }
		} else if (edit && edit->composition) {
			compositionFirst=std::min(edit->state.anchor,edit->state.caret); compositionLast=compositionFirst+edit->composition->text.size();
			caret=compositionFirst+edit->composition->selectionStart.value_or(edit->composition->text.size());
			anchor=caret;
			if (edit->composition->selectionLength) caret+=*edit->composition->selectionLength;
		}
		if (edit && !edit->nativePresentation && edit->composition) {
			float first=0,last=0;
			if (!position(compositionFirst,first) || !position(compositionLast,last)) { fail(); continue; }
			if (compositionFirst!=compositionLast) ranges.emplace_back(first,last);
		}
		if (!impl->EnsureCompositions(entry,ranges.size(),changed)) { fail(); continue; }
		float caretX=0,anchorX=0;
		if (!position(caret,caretX) || !position(anchor,anchorX)) { fail(); continue; }
		const auto viewportOrigin=viewport->GetAbsoluteOffset(Rml::BoxArea::Content);
		entry.localViewport={viewportOrigin.x,viewportOrigin.y,viewportSize.x,viewportSize.y};
		if (!Finite(entry.localViewport) || !std::isfinite(entry.baselineX) || !std::isfinite(entry.baselineY) ||
			!std::isfinite(metrics.ascent) || !std::isfinite(metrics.descent) || !std::isfinite(metrics.ascent+metrics.descent) || metrics.ascent+metrics.descent<=0) { fail(); continue; }
		const float caretWidth=std::max(1.f,impl->Length(spec.caret,"width",ratio,viewportSize.x,ratio));
		const float inset=std::min(2.f*ratio,viewportSize.x*.25f);
		float scroll=entry.scroll;
		const float unscrolledOrigin=entry.baselineX-viewportOrigin.x+entry.scroll;
		if (edit) {
			const float x=unscrolledOrigin+caretX-scroll;
			if (x<inset) scroll=std::floor(scroll+x-inset);
			else if (x+caretWidth>viewportSize.x-inset) scroll=std::ceil(scroll+x+caretWidth-(viewportSize.x-inset));
			scroll=std::clamp(scroll,0.f,std::ceil(std::max(0.f,unscrolledOrigin+entry.run->width+caretWidth+inset-viewportSize.x)));
		}
		changed|=impl->Property(spec.text,"left",Pixels(baseLeft-scroll));
		const float scrollDelta=scroll-entry.scroll; entry.scroll=scroll;
		entry.baselineX-=scrollDelta;
		const float top=entry.baselineY-metrics.ascent, height=metrics.ascent+metrics.descent;
		entry.localCaret={entry.baselineX+caretX,top,caretWidth,height};
		changed|=impl->Rectangle(entry,spec.caret,entry.baselineX+caretX,top,caretWidth,height);
		changed|=impl->Display(spec.caret,edit!=nullptr);
		const bool blink=steadyCaret || (edit && (edit->composition || edit->nativeUnsettled)) || std::fmod(std::max(0.0,seconds-entry.blinkEpoch),1.0)<.5;
		changed|=impl->Property(spec.caret,"opacity",blink ? "1" : "0");
		changed|=impl->Rectangle(entry,spec.selection,entry.baselineX+std::min(anchorX,caretX),top,std::abs(caretX-anchorX),height);
		changed|=impl->Display(spec.selection,edit && anchor!=caret);
		for (std::size_t index=0;index<=entry.compositions.size();++index) {
			auto* part=index ? entry.compositions[index-1].get() : impl->Element(spec.composition);
			const bool visible=index<ranges.size();
			if (visible) {
				changed|=impl->Property(part,"position","absolute"); changed|=impl->Property(part,"transform","none");
				const auto [first,last]=ranges[index];
				changed|=impl->Rectangle(entry,part,entry.baselineX+first,entry.baselineY+metrics.descent,
					last-first,std::max(1.f,impl->Length(spec.composition,"height",ratio,viewportSize.y,ratio)));
			}
			changed|=impl->Display(part,spec.composition,visible);
		}
		entry.geometryReady=scrollDelta==0;
		if (spec.colorEscapes && edit && !edit->conflict && !edit->composition) {
			openColorId = id;
			openColorEdit = edit;
			openColorRaw = std::move(rawText);
		}
	}
	if (!openColorId.empty() && openColorEdit) {
		impl->PaintColorEditor(openColorId, impl->entries.at(openColorId), *openColorEdit, openColorRaw, ratio, textScale, changed);
	} else {
		impl->HideColorEditor(changed);
	}
	return changed;
}
std::optional<NumberTextHit> NumberControlView::Hit(Rml::Element* hit,float x,float y,const Interaction& interaction,const std::string& captured) const {
	if (!std::isfinite(x) || !std::isfinite(y)) return {};
	for (const auto& [id,entry]:impl->entries) {
		if (!captured.empty() && captured!=id) continue;
		const auto view=interaction.Widget(id); if (!impl->Fresh(entry) || !view || !view->number || !view->number->active ||
			interaction.Focused()!=id || !interaction.CanActivate(id) || view->number->identity!=entry.identity || !impl->SamePresentation(entry,*view->number)) continue;
		auto* viewport=impl->Element(entry.spec.viewport); if (!viewport || !viewport->IsVisible(true)) continue;
		if (captured.empty() && !Within(hit,viewport)) continue;
		Rml::Vector2f point(x,y); if (!viewport->Project(point) || !std::isfinite(point.x) || !std::isfinite(point.y)) return {};
		const auto origin=viewport->GetAbsoluteOffset(Rml::BoxArea::Content),size=viewport->GetBox().GetSize(Rml::BoxArea::Content);
		if (captured.empty() && (point.x<origin.x || point.y<origin.y || point.x>=origin.x+size.x || point.y>=origin.y+size.y)) continue;
		const auto byte=entry.run->HitTestLtr(point.x-entry.baselineX); if (!byte) return {};
		if (entry.spec.masked) {
			if (*byte>=entry.maskBoundaries.size()) return {};
			return NumberTextHit{id,entry.identity,entry.maskBoundaries[*byte]};
		}
		if (entry.spec.colorEscapes) {
			const std::size_t raw = MapVisibleToRawOffset(entry.colorParsed, entry.colorRawSize, *byte);
			return NumberTextHit{id,entry.identity,raw};
		}
		return NumberTextHit{id,entry.identity,*byte};
	}
	return {};
}
ColorEditorHit NumberControlView::HitColorEditor(float x, float y, const Interaction& interaction) const {
	ColorEditorHit none;
	if (!impl->colorUi.open || !std::isfinite(x) || !std::isfinite(y)) return none;
	auto* root = impl->colorUi.root.get();
	if (!root || !PointInElement(root, x, y)) return none;
	const auto view = interaction.Widget(impl->colorUi.activeControl);
	if (!view || !view->number || !view->number->active ||
		interaction.Focused() != impl->colorUi.activeControl ||
		view->number->identity != impl->colorUi.activeIdentity) return none;

	for (int i = 0; i < kRainbowColorCount; ++i) {
		if (PointInElement(impl->colorUi.swatches[i].get(), x, y)) {
			return {ColorEditorHit::Kind::Swatch, i, impl->colorUi.swatchFits[i],
				impl->colorUi.activeControl, impl->colorUi.activeIdentity};
		}
	}
	static constexpr std::array<ColorEditorHit::Kind, Impl::ColorEditorUi::kActionCount> kActionKinds{{
		ColorEditorHit::Kind::Default,
		ColorEditorHit::Kind::Gradient,
		ColorEditorHit::Kind::SelectAll,
		ColorEditorHit::Kind::Clear,
		ColorEditorHit::Kind::Done,
	}};
	const std::array<bool, Impl::ColorEditorUi::kActionCount> enabled{{
		impl->colorUi.defaultFits,
		impl->colorUi.gradientFits,
		!impl->entries.at(impl->colorUi.activeControl).colorParsed.visible.empty(),
		impl->colorUi.clearEnabled,
		true,
	}};
	for (int i = 0; i < Impl::ColorEditorUi::kActionCount; ++i) {
		if (PointInElement(impl->colorUi.actions[i].get(), x, y)) {
			return {kActionKinds[i], -1, enabled[i], impl->colorUi.activeControl, impl->colorUi.activeIdentity};
		}
	}
	return {ColorEditorHit::Kind::Panel, -1, true, impl->colorUi.activeControl, impl->colorUi.activeIdentity};
}
bool NumberControlView::SetColorEditorHover(const ColorEditorHit& hover) {
	if (impl->colorUi.hover == hover) return false;
	impl->colorUi.hover = hover;
	return true;
}
bool NumberControlView::SetColorEditorPressed(const ColorEditorHit& pressed) {
	if (impl->colorUi.pressed == pressed) return false;
	impl->colorUi.pressed = pressed;
	return true;
}
bool NumberControlView::HasOpenColorEditor() const {
	return impl->colorUi.open;
}
bool NumberControlView::ContainsColorEditorElement(Rml::Element* element) const {
	return impl->colorUi.open && impl->colorUi.root && Within(element, impl->colorUi.root.get());
}
std::optional<NumberTextGeometry> NumberControlView::Geometry(const std::string& id,const Interaction& interaction) const {
	const auto found=impl->entries.find(id); if (found==impl->entries.end() || !found->second.geometryReady) return {};
	const auto& entry=found->second; const auto view=interaction.Widget(id);
	if (!impl->Fresh(entry) || !view || !view->number || !view->number->active || interaction.Focused()!=id ||
		!interaction.CanActivate(id) || view->number->identity!=entry.identity || !impl->SamePresentation(entry,*view->number)) return {};
	Rml::Rectanglef caret,viewport;
	if (!Rml::ElementUtilities::GetBoundingBox(caret,impl->Element(entry.spec.caret),Rml::BoxArea::Border) ||
		!Rml::ElementUtilities::GetBoundingBox(viewport,impl->Element(entry.spec.viewport),Rml::BoxArea::Content)) return {};
	if (!Finite(BoundsOf(caret)) || !Finite(BoundsOf(viewport)) || caret.Width()<=0 || caret.Height()<=0 || viewport.Width()<=0 || viewport.Height()<=0) return {};
	return NumberTextGeometry{id,entry.identity,BoundsOf(caret),BoundsOf(viewport),entry.scroll};
}
std::shared_ptr<const TextRun> NumberControlView::CommandRun(const std::string& id,NumberEditIdentity expected,
	const Interaction& interaction,std::string& error) const {
	error.clear(); const auto found=impl->entries.find(id); const auto view=interaction.Widget(id);
	if (found==impl->entries.end() || !view || !view->number || !view->number->active ||
		!expected.session || !expected.revision || view->number->identity!=expected ||
		interaction.Focused()!=id || !interaction.CanActivate(id) || view->number->composition ||
		view->number->conflict || view->pending || view->number->nativePresentation || view->number->nativeUnsettled) { error="Number command editor is stale or unavailable"; return {}; }
	auto* parent=impl->Element(found->second.spec.text);
	if (!parent || !parent->IsVisible(true)) { error="Number command typography is unavailable"; return {}; }
	auto* typography=parent;
	if (parent->GetNumChildren()==1 && parent->GetChild(0)->GetTagName()=="#text") typography=parent->GetChild(0);
	const auto font=typography->GetFontFaceHandle();
	if (!font || !impl->query) { error="Number command font is unavailable"; return {}; }
	const auto& plain=view->number->state.text;
	if (found->second.spec.colorEscapes) {
		const ColoredString parsed = ParseColoredString(plain);
		const auto shown = impl->query(font, parsed.visible, typography->GetComputedValues().letter_spacing());
		if (!shown || !shown->monotonicLtr || shown->text != parsed.visible) {
			error = "Number command requires a current scalar LTR text run"; return {};
		}
		auto run = std::make_shared<TextRun>(*shown);
		run->text = plain;
		for (auto& caret : run->carets) {
			caret.byteOffset = MapVisibleToRawOffset(parsed, plain.size(), caret.byteOffset);
		}
		// An escape-only raw string (e.g. "^a" or "^7") has empty visible text so
		// MapVisibleToRawOffset maps visible 0 to plain.size(). Ensure both 0 and
		// plain.size() exist in run->carets so EvaluateTextEditCommand never rejects
		// keys on escape-only values.
		if (!run->carets.empty() && run->carets.front().byteOffset != 0) {
			auto startCaret = run->carets.front();
			startCaret.byteOffset = 0;
			run->carets.insert(run->carets.begin(), startCaret);
		}
		if (!plain.empty() && (run->carets.empty() || run->carets.back().byteOffset != plain.size())) {
			auto endCaret = run->carets.empty() ? decltype(run->carets)::value_type{} : run->carets.back();
			endCaret.byteOffset = plain.size();
			run->carets.push_back(endCaret);
		}
		for (auto& glyph : run->glyphs) {
			glyph.byteStart = MapVisibleToRawOffset(parsed, plain.size(), glyph.byteStart);
			glyph.byteEnd = MapVisibleToRawOffset(parsed, plain.size(), glyph.byteEnd);
		}
		return run;
	}
	if (!found->second.spec.masked) {
		auto run=impl->query(font,plain,typography->GetComputedValues().letter_spacing());
		if (!run || !run->monotonicLtr || run->text!=plain) {
			error="Number command requires a current scalar LTR text run"; return {};
		}
		return run;
	}
	Mask mask; if (!MaskOf(plain,mask)) { error="Masked command text starts inside a scalar"; return {}; }
	const auto shown=impl->query(font,mask.text,typography->GetComputedValues().letter_spacing());
	if (!shown || !shown->monotonicLtr || shown->text!=mask.text) {
		error="Number command requires a current scalar LTR text run"; return {};
	}
	auto run=std::make_shared<TextRun>(*shown); run->text=plain;
	const auto plainOffset=[&](std::size_t& offset) {
		if (offset>=mask.boundaries.size()) return false;
		offset=mask.boundaries[offset]; return true;
	};
	for (auto& caret:run->carets) if (!plainOffset(caret.byteOffset)) { error="Masked command run is malformed"; return {}; }
	for (auto& glyph:run->glyphs)
		if (!plainOffset(glyph.byteStart) || !plainOffset(glyph.byteEnd)) { error="Masked command run is malformed"; return {}; }
	return run;
}
} // namespace openq4::ui
