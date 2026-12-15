// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once
#include "Vector.h"
#include "Hud.h"
#include "VectorCompile.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Geometry.h>
#include <RmlUi/Core/Decorator.h>
#include <RmlUi/Core/Texture.h>
#include <cstdint>
#include <memory>

namespace openq4::ui {
class Host;
struct Node;
struct Value;
struct TextRun;
struct RuntimeStatistics;
// Multiply-blended paths submit through this reserved texture source. The
// renderer resolves it to the host's multiply material, never to an image.
inline constexpr const char* MultiplySource = "q4-blend-multiply";
inline constexpr Rml::TextureHandle MultiplyTexture = ~static_cast<Rml::TextureHandle>(0);
// One fill-only analytic mask is a partition of non-overlapping coverage
// cells. Mark that guarantee without allocating a host texture.
inline constexpr const char* CoverageSource = "q4-mask-coverage";
inline constexpr Rml::TextureHandle CoverageTexture = MultiplyTexture-1;
// A presentation recording may keep image sampling live while its layout,
// geometry and mask remain stationary. The coordinates outlive recordings.
using ImageCoordinates = std::array<double,4>;
class ImageSamplingInterface {
public:
	virtual ~ImageSamplingInterface() = default;
	virtual void SetImageSampling(std::shared_ptr<const ImageCoordinates> coordinates) = 0;
};
class LinearMaskInterface {
public:
	virtual ~LinearMaskInterface() = default;
	virtual bool SubmitLinearMask(const LinearMask& mask, std::shared_ptr<const LinearMask> live) = 0;
};
class VectorGeometry {
public:
	void SetLinearMaskInterface(LinearMaskInterface* value) { linearMasks=value; }
	void Configure(const std::vector<VectorPath>& paths, Host& host, RuntimeStatistics& statistics);
	void Configure(std::shared_ptr<const std::vector<VectorPath>> paths, Host& host, RuntimeStatistics& statistics);
	// Copy authored paths and shared host ownership only; compiled geometry is
	// always invalidated, including when replacing an already rendered copy.
	void CopyArtworkFrom(const VectorGeometry& source);
	void Render(Rml::Element& element, bool inheritOpacity);
	// Validate a recorded paint against a freshly resolved projection. Only
	// an analytic mask may change; ordinary vector coverage must still match.
	bool UpdateReplayProjection(Rml::Element& element, const Rml::Matrix4f& transform);
	bool HitTest(Rml::Element& element, Rml::Vector2f outputPoint);
	bool HasHitArea(Rml::Element& element);
private:
	friend class VectorCompileBatch;
	bool PrepareHitGeometry(Rml::Element& element, Rml::Vector2f& origin);
	// The output pixels the paths' coverage can reach under `options`: their
	// resolved control points' box (which bounds the curves they shape),
	// widened by the widest stroke's furthest join or cap and a pixel of
	// coverage on each side. False when there is no finite point to bound.
	bool ArtworkExtent(const VectorOptions& options, double extent[4]);
	// ArtworkExtent's local part for one size and path generation: the
	// control points' box in dp and the widest stroke's parameters.
	struct LocalExtent {
		std::uint64_t generation = ~std::uint64_t{0};
		double width = -1, height = -1;
		bool valid = false, stroked = false;
		double left = 0, top = 0, right = 0, bottom = 0;
		double strokeDp = 0, strokePixels = 0, strokeMiter = 1;
	} localExtent;
	const std::vector<VectorPath>& Paths() const {
		static const std::vector<VectorPath> empty;
		return sharedPaths ? *sharedPaths : empty;
	}
	// What a deferred compilation names: this geometry while it lives, its
	// paths as they were, and their generation (a reconfiguration drops it).
	std::shared_ptr<VectorGeometry*> self;
	std::shared_ptr<const std::vector<VectorPath>> sharedPaths;
	std::uint64_t compileGeneration = 0;
	std::vector<VectorMesh> hitGeometry;
	std::array<double,6> hitSignature{};
	bool hitPrepared = false, hitValid = false, hitArea = false;
	// One compiled form of the paths: meshes in output pixels for a
	// signature (size, transform, sub-pixel phase, cache region), and their
	// uploaded geometry at one opacity. Consecutive meshes that draw the same
	// way upload as one geometry, so a vector of many paths (a snow layer, a
	// band's frost) is a draw or two rather than one per path.
	struct Compilation {
		std::array<double,12> signature{};
		std::shared_ptr<const CompiledVectorMeshes> compiled;
		std::vector<Rml::Geometry> geometry;
		std::vector<bool> multiplied; // Parallel to geometry: drawn with the multiply texture.
		double opacity = -1;
	};
	// Most recent first. A resting element keeps one exact compilation; an
	// element moving by translation alone keeps a few quarter-pixel phases,
	// or half-pixel ones once it has kept sliding (SlidingHalfPhaseRenders).
	std::vector<Compilation> cache;
	int slidingRenders = 0; // Consecutive renders that moved by translation alone.
	Rml::Texture multiply, coverage;
	Host* host = nullptr;
	LinearMaskInterface* linearMasks = nullptr;
	RuntimeStatistics* statistics = nullptr;
	std::array<double,12> previous{}; // The exact signature of the last render.
	double previousX = 0, previousY = 0; // Its whole output translation.
	double localScale = 0; // A local mesh's output scale at its last render.
	bool valid = false;
	bool cachedAntialias = true;
	std::array<float,6> renderInputs{};
	Rml::Matrix4f renderTransform=Rml::Matrix4f::Identity(), cachedTransform=Rml::Matrix4f::Identity();
	Rml::Rectanglei renderScissor;
	Rml::Vector2i renderViewport;
	Rml::Vector2f cachedTranslation;
	bool renderReady=false, renderInheritOpacity=false, cachedLocalMesh=false, cachedPartition=false;
	std::shared_ptr<LinearMask> replayMask;
};
class VectorElement final : public Rml::Element {
public:
	explicit VectorElement(const Rml::String& tag) : Rml::Element(tag) {}
	void Configure(const Node& node, Host& host, RuntimeStatistics& statistics);
	void CopyArtworkFrom(const VectorElement& source);
	void SetLiteralText(bool value) { literalText = value; }
	void SetCanonicalText(const std::string& text);
	void SetColoredTextRun(std::shared_ptr<const TextRun> run, std::vector<std::array<std::uint8_t,4>> glyphRgba, Rml::Vector2f lineOffset);
	void ClearColoredTextRun();
	bool SetImageSource(const std::string& source);
	void SetImageCoordinate(const std::string& property, double value);
	// A signal fault's live values (dither, strength, phase), which its
	// compiled backdrop filter and any recorded frame read as they draw:
	// animating one changes paint only, never style. Null on other nodes.
	void SetBackdropFault(int index, float value) { if (backdropFault && index>=0 && index<3) (*backdropFault)[size_t(index)]=value; }
	std::shared_ptr<const std::array<float,3>> BackdropFault() const { return backdropFault; }
	// Death optics live values (grade, trauma, tunnel, pulse, focus-x, focus-y,
	// strogg, defocus), which its compiled backdrop filter and any recorded
	// frame read as they draw: animating one changes paint only, never style.
	void SetBackdropDeath(int index, float value) { if (backdropDeath && index>=0 && index<8) (*backdropDeath)[size_t(index)]=value; }
	std::shared_ptr<const std::array<float,8>> BackdropDeath() const { return backdropDeath; }
	// Wake / consciousness optics live values (focus, lids, drift, warmth).
	void SetBackdropWake(int index, float value) { if (backdropWake && index>=0 && index<4) (*backdropWake)[size_t(index)]=value; }
	std::shared_ptr<const std::array<float,4>> BackdropWake() const { return backdropWake; }
	// Isolated opacity changes paint only. Canonical presentation callers can
	// resolve this element's non-inherited filter without updating the tree.
	bool SetPresentationOpacity(const std::string& filter, float density, Rml::Vector2f dimensions);
	bool SetPresentationTransform(const Value& transform, float density, Rml::Vector2f dimensions);
	bool UpdateReplayProjection();
	// Only isolated leaf images/text can update a recorded opacity. Crossing
	// zero or one changes the rendered layer topology and requires repaint.
	bool UpdateReplayOpacity(float opacity);
	std::shared_ptr<const float> ReplayOpacity() const { return replayOpacity; }
	bool ReplayOpacityIsText() const { return replayText; }
	void SetImageSamplingInterface(ImageSamplingInterface* value) { imageSampling=value; }
	void SetLinearMaskInterface(LinearMaskInterface* value) { mask.SetLinearMaskInterface(value); }
	void RenderMask() { mask.Render(*this,false); }
	bool AllowsMaskedPoint(Rml::Vector2f point) { return !hasMask || mask.HitTest(*this,point); }
	bool HasMaskArea() { return !hasMask || mask.HasHitArea(*this); }
protected:
	void OnRender() override;
	bool IsRenderSuppressed() override;
private:
	RuntimeStatistics* measurements=nullptr;
	VectorGeometry paint, mask;
	bool legacyText=false, legacyTextClip=false, literalText=false;
	std::uint8_t authoredTextAlpha=255;
	Host* textHost=nullptr;
	std::string text;
	std::shared_ptr<const TextRun> coloredRun;
	std::vector<std::array<std::uint8_t,4>> coloredGlyphRgba;
	Rml::Vector2f coloredLineOffset{};
	std::vector<Rml::Geometry> coloredGeometry;
	std::vector<Rml::Texture> coloredTextures;
	float coloredBuiltOpacity=-1.f;
	bool coloredDirty=false;
	void RenderColoredText();
	struct LegacyTextItem {
		std::string material;
		std::array<float,8> quad{};
		std::array<float,4> uv{0,0,1,1}, colour{1,1,1,1};
	};
	std::vector<LegacyTextItem> textItems;
	std::vector<HudPrimitive> legacyTextScratch;
	std::vector<Rml::Geometry> textGeometry;
	std::vector<Rml::Texture> textTextures;
	std::array<float,12> textSignature{};
	std::string layoutText, layoutFamily;
	std::array<float,5> textLayoutSignature{};
	bool textLayoutValid=false;
	void RenderLegacyText();
	void RenderImage();
	bool coordinatesImage = false, additiveImage = false;
	std::string imageSource;
	std::shared_ptr<ImageCoordinates> imageCoordinates=std::make_shared<ImageCoordinates>(ImageCoordinates{0,0,1,1});
	ImageSamplingInterface* imageSampling=nullptr;
	std::shared_ptr<float> replayOpacity;
	std::shared_ptr<std::array<float,3>> backdropFault;
	std::shared_ptr<std::array<float,8>> backdropDeath;
	std::shared_ptr<std::array<float,4>> backdropWake;
	bool replayText=false;
	std::array<double,11> imageSignature{};
	Rml::Texture imageTexture;
	Rml::Geometry imageGeometry;
	bool hasMask = false;
	bool replayProjection = false;
};
class VectorMaskInstancer final : public Rml::DecoratorInstancer {
public:
	VectorMaskInstancer();
	Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary&,
		const Rml::DecoratorInstancerInterface&) override;
};
} // namespace openq4::ui
