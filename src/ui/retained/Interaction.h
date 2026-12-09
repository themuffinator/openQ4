// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once
#include "Document.h"
#include "ColorText.h"
#include "ScrollGeometry.h"
#include "TextEdit.h"
#include "TextEditCommand.h"
#include "NativeTextEditor.h"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <set>

namespace openq4::ui {
// Exact original bound lease presence, independent of current input eligibility.
enum class NativeTextPresence { PresentExact, AbsentOriginal, BusyOrUnknown };
enum class MenuInput { Next, Previous, Up, Down, Left, Right, Accept, Back, Home, End, PageUp, PageDown };
struct ControlBounds { float x = 0, y = 0, width = 0, height = 0; bool visible = false; };
struct ControlAction {
	enum class Kind { Activate, Back } kind = Kind::Activate;
	std::string document, node, action, event;
	std::optional<StateValue> proposal;
	std::uint64_t proposalToken = 0;
	std::uint64_t modalToken = 0; // Transient scope identity for every Back record.
	std::uint64_t editSession = 0, editRevision = 0; // Number proposals only; never persisted.
	// Non-numeric value controls carry the value from which this step was made.
	// Queued steps chain through their predecessors; external changes invalidate
	// a stale step instead of silently replacing the newly observed value.
	std::optional<StateValue> proposalBaseline;
	bool proposalBaselineMixed = false;
	std::uint64_t contextToken = 0; // Button/choice subject lifetime; transient, never restored.
};
struct ControlFeedback { std::string node, timeline; ControlState state = ControlState::Default; };
// A menu's sound vocabulary (visual section 8), one cue per semantic event and
// never one per device source, animation frame or refresh. Focus: the lit
// control or option changed (main_menu_mouseover). Activate: an activation
// completed, a value cycled, or a list, edit or dialog opened or closed
// (main_menu_selection). The host decides what each sounds like.
struct ControlCue {
	enum class Kind { Focus, Activate } kind = Kind::Activate;
	std::string node;
};
struct InteractionSnapshot {
	struct Modal { std::string root, restore; bool authored = false; };
	std::string focus;
	std::vector<Modal> modals;
	std::map<std::string,bool> enabled;
	std::map<std::string,ControlState> presented;
	bool focusPending = false;
	std::string pendingFocus;
};
struct NumberEditIdentity {
	std::uint64_t session = 0, revision = 0;
	bool operator==(const NumberEditIdentity&) const = default;
};
// Copied observation of the stored active local editor, never native authority.
struct NumberNativeCandidate {
    std::string control;
    NumberEditIdentity identity;
    std::uint64_t modalToken=0;
};
// ClipboardMasked: a masked field refused a copy or cut (it stays last).
enum class NumberEditNotice { None, ClipboardReadFailed, ClipboardWriteFailed, ClipboardRejected, ClipboardMasked };
enum class NumberColorAction { Swatch, Default, Gradient, Clear };
struct NumberEditView {
	NumberEditNotice notice = NumberEditNotice::None;
	bool masked = false; // The field presents a mask (NumberSpec::masked).
	bool colorEscapes = false; // The field hides caret color escapes and enables the color editor.
	ColorPaint activeBrush = ColorPaint::Default();
	bool brushExplicit = false;
	int gradientPreset = 0;
	bool lastWasGradient = false;
	std::size_t maxBytes = 1024;
	TextEditState state;
	std::optional<TextInputEvent> composition;
	NumberEditIdentity identity;
	TextNumberStatus status = TextNumberStatus::Empty;
	bool dirty = false, conflict = false, canUndo = false, canRedo = false;
	bool active = false; // Restored text waits for fresh eligible focus.
	// Full native bytes/ranges, separate from stable state and the legacy overlay.
	std::optional<NativeTextSnapshot> nativePresentation;
	bool nativeUnsettled = false;
};
struct NumberDraftStamp {
	std::string control;
	std::uint64_t lifetime = 0, revision = 0;
	bool operator==(const NumberDraftStamp&) const = default;
};
struct NumberDraftBarrier {
	std::uint64_t instance = 0;
	// Every extant editor, including clean/inactive editors, in document order.
	std::vector<NumberDraftStamp> editors;
	bool operator==(const NumberDraftBarrier&) const = default;
};
struct NumberDraftStatus {
	std::string control;
	TextNumberStatus status = TextNumberStatus::Empty;
	bool dirty = false, conflict = false, pending = false, composing = false, active = false;
	// Collection/group presentation has not settled into stable local history.
	bool nativeUnsettled = false;
};
struct NumberDraftSummary {
	NumberDraftBarrier barrier;
	std::vector<NumberDraftStatus> blocking;
};
struct ScrollReadback {
    ScrollGeometry geometry;
    double dpRatio = 1, lineStep = 36; // Measured local pixels, converted once from authored dp.
    std::uint64_t geometryToken = 0;
    bool available = false;
};
struct ScrollCommand {
    std::string control;
    std::uint64_t modalToken = 0, geometryToken = 0, sourceToken = 0;
    ScrollStep step = ScrollStep::LineForward;
    bool drag = false;
    double pointer = 0, grabFraction = 0;
};
struct WidgetViewState {
	ControlRole role = ControlRole::Button;
	StateValue accepted;
	bool mixed = false;
	std::optional<StateValue> preview, pending, rejected;
	std::uint64_t proposalToken = 0;
	bool popupOpen = false;
	std::string highlight;
	unsigned firstVisible = 0;
	std::optional<NumberEditView> number;
	std::optional<ScrollReadback> scroll;
	std::uint64_t popupToken = 0, popupRevision = 0, revealRevision = 0;
	double popupOffsetDp = 0;
};
struct NumberEditorSnapshot {
	TextEditState state;
	std::vector<TextEditState> undo, redo;
	double baselineValue = 0;
	std::string baselineText;
	bool conflict = false;
};
struct ValueWidgetSnapshot {
	static constexpr std::size_t MaxNumberEditors = 256;
	static constexpr std::size_t MaxNumberTextBytes = 16 * 1024 * 1024;
	struct Widget {
		ControlRole role = ControlRole::Button;
		unsigned firstVisible = 0;
		std::optional<NumberEditorSnapshot> number;
		std::optional<double> scrollOffsetDp;
	};
	unsigned version = 2;
	std::map<std::string,Widget> widgets;
};

// Pure semantic interaction shared by the game and editor. The layout adapter
// supplies current projected boxes and hit IDs; this class never reads a device.
class Interaction {
public:
    enum class DocumentVacancy { Vacant, Bound, BusyOrUnknown };
    DocumentVacancy NativeDocumentVacancy() const noexcept;
    bool ObserveNumberNativeCandidate(NumberNativeCandidate&) const noexcept;
	Interaction();
	~Interaction();
	Interaction(const Interaction&);
	Interaction(Interaction&&) noexcept;
	Interaction& operator=(const Interaction&) = delete;
	Interaction& operator=(Interaction&&) = delete;
	// Copies are pure preparation views, never native authorities. Validate the
	// original complete draft/native barriers before replacing the live state.
	// Adopt stages retirement first; success retires any live native binding.
	// Save-only copies and failed adoption cannot retire the originating binding.
	bool CanAdopt(const Interaction& candidate, std::string& error) const;
	bool Adopt(Interaction&& candidate, std::string& error);
	void Reset(const DocumentModel& model);
	void SetBounds(const std::map<std::string,ControlBounds>& bounds, bool freshLayout = true);
	void InvalidateLayout();
	// Called before incoming bindings/bounds can invalidate the old selection.
	// Visible authored scopes must form one outer-to-inner ancestry chain. A
	// rejected chain blocks all input until a valid synchronization succeeds.
	bool SyncAuthoredModals(const std::vector<std::string>& roots, std::string& error);
	bool HasAuthoredModals() const { return !authoredModals.empty(); }
	bool CanDispatchModalBack(const ControlAction& action) const;
	std::uint64_t ModalToken() const { return modalBlocked ? 0 : modalToken; }
	bool CanDispatchControlAction(const ControlAction& action) const;
	bool AllowsNode(const std::string& id) const { return !modalBlocked && Within(id,Modal()); }
	// Complete evaluated value-control map; invalid input leaves all interaction
	// state unchanged. Values outside slider bounds or choice lists remain data.
	bool SetReadbacks(const std::map<std::string,ControlReadback>& readbacks, std::string& error);
    // Complete actual-layout table; no application value or action is involved.
    // A coordinated layout may defer eligibility until its immediately following
    // SetBounds call; ordinary readback updates still invalidate input at once.
    bool SetScrollReadbacks(const std::map<std::string,ScrollReadback>&, std::string& error, bool deferRefresh = false);
    std::optional<double> PendingScrollOffset(const std::string&) const;
    bool AcknowledgeScrollRestore(const std::string&, double offsetDp);
    std::vector<ScrollCommand> TakeScrollCommands();
    bool CanDispatchScrollCommand(const ScrollCommand&) const;
    bool ScrollPulse(const std::string&, ScrollStep);
    // Choice-owned local scrolling. Exact open/revision/geometry proof comes
    // from fresh rendered popup layout; never enters the application queue.
    bool SetChoiceScrollReadback(const std::string&, std::uint64_t openToken,
        std::uint64_t revision, const ScrollReadback&, bool revealConsumed);
    bool ChoiceScrollPulse(const std::string&, ScrollStep);
    bool ChoiceScrollReady(const std::string&) const;
    // Direct touch drag scrolling inside an open choice popup (section 13.6).
    bool SetChoiceScrollOffset(const std::string& id, double offsetPixels);
    // Cancel an armed option/thumb press inside an open popup without closing it.
    void CancelPopupArm();
    // Programmatic local popup state, without device events or value proposals.
    // Open requires focused eligibility and no held/armed input. Close and
    // scroll name the exact opening; scroll additionally binds current layout.
    bool OpenChoicePopup(const std::string& id);
    bool CloseChoicePopup(const std::string& id, std::uint64_t openToken);
    // Retire invalid presentation for this exact opening, including held input.
    // Held sources remain quarantined until their matching release.
    bool InvalidateChoicePopup(const std::string& id, std::uint64_t openToken);
    // Publish whether this exact opening has a current measured presentation.
    // An opening awaiting its first painted layout is pending, not invalid: it
    // stays open and simply refuses to accept an option.
    bool SetChoicePopupMeasured(const std::string& id, std::uint64_t openToken, bool measured) noexcept;
    bool ChoicePopupMeasured(const std::string& id) const noexcept;
    bool ScrollChoicePopup(const std::string& id, std::uint64_t openToken,
        std::uint64_t geometryToken, ScrollStep step);
	bool SetEnabled(const std::string& id, bool enabled);
	bool Focus(const std::string& id);
	void Hover(const std::string& id);
	// The most recent input device sets the presentation (section 13.4).
	// While the pointer leads, a focused button or toggle shows as the pointer
	// finds it, hovered or at rest, so only the control under the pointer is
	// lit; the focus stays for the next navigation input. Value controls keep
	// showing focus, as an edit in progress must.
	void SetPointerPresentation(bool pointer);
	// Layout supplies a track fraction (increasing toward maximum, including
	// outside-track values during capture) or a stable popup option ID.
	void PointerPart(const std::string& id, std::optional<double> trackFraction = {}, const std::string& option = {}, bool scrollThumb = false, bool choiceTrack = false);
	std::string CapturedPointerControl() const { return dragging; }
	// The choice whose list is open; empty while every list is closed.
	const std::string& OpenPopup() const { return popup; }
	// Whether a number or text field holds an editor: an edit begun and not
	// yet committed or cancelled, whose caret blinks.
	bool HasEditor(const std::string& id) const {
		const auto found = items.find(id); return found != items.end() && found->second.number.has_value();
	}
	bool HasEditors() const {
		return std::any_of(items.begin(),items.end(),[](const auto& item){return item.second.number.has_value();});
	}
	void Pointer(bool down);
	void Input(MenuInput input, bool down);
    // Record held sources while native layout is unavailable, without dispatch.
    void QuarantineInput(MenuInput input, bool down);
	// A wheel pulse is not a physical source release. Preserve held-source
	// quarantine while issuing one independent navigation step.
	void NavigationPulse(MenuInput input);
	// Cancel arms without forgetting held inputs. Their eventual releases must
	// not activate a different control after replacement, focus loss or a modal.
	void Cancel();
	// After Cancel/Restore and adapter source quarantine, release logical held
	// latches without changing focus, arms, feedback, actions or presentation.
	void ReleaseInputSources();
	bool PushModal(const std::string& root);
	bool PopModal();
	std::string Focused() const { return focused; }
	std::string Hovered() const { return hovered; }
	const std::string& Modal() const { static const std::string empty; return modals.empty() ? empty : modals.back().root; }
	std::optional<ControlState> State(const std::string& id) const;
	std::vector<ControlFeedback> TakeFeedback();
	std::vector<ControlAction> TakeActions();
	// The cues of the input routed since the last call, in order. Activate
	// cues come from here; a value slider's step is silent, as a stock
	// sliderDef ran no action while its value moved, and programmatic focus,
	// popups and edits are silent too. Only the runtime knows which pointer
	// moves are a device's, so it records the Focus cues (Runtime::TakeCues).
	// A host that never takes them (a developer preview) keeps the first 64.
	std::vector<ControlCue> TakeCues();
	void CueFocus(const std::string& node) { if (cues.size() < 64) cues.push_back({ControlCue::Kind::Focus,node}); }
	bool PointerHeld() const { return pointerHeld; }
	bool CanActivate(const std::string& id) const { return !focusPending && Eligible(id); }
	bool Overflowed() const { return overflowed; }
	// Capture persistent semantics only. Restore cancels queued actions/arms and
	// hover, preserves receiving-instance held latches, and awaits fresh bounds.
	InteractionSnapshot Capture() const;
	bool Restore(const InteractionSnapshot& snapshot, std::string& error);
	std::optional<WidgetViewState> Widget(const std::string& id) const;
	// Any control's role, buttons included (Widget describes value controls).
	std::optional<ControlRole> Role(const std::string& id) const {
		const auto found = items.find(id); return found == items.end() ? std::nullopt : std::optional(found->second.control.role);
	}
	bool AcknowledgeProposal(const std::string& id, std::uint64_t token, bool accepted);
	// Explicit local editing. Begin requires focused eligibility; repeated Begin
	// preserves an existing non-conflicted buffer. No method writes accepted state.
	// Every mutation checks the exact session/revision exposed by Widget().number.
	bool BeginNumberEdit(const std::string& id, std::string& error);
	// Explicit conflict decision, separate from focusing/resuming a draft.
	// Keep adopts the current baseline without committing text; Reload replaces
	// local text/history. Both require the exact active edit identity.
	bool ResolveNumberConflict(const std::string& id, NumberEditIdentity expected,
		bool keepDraft, std::string& error);
	bool SetNumberSelection(const std::string& id, NumberEditIdentity expected,
		std::size_t anchor, std::size_t caret, std::string& error);
	bool ApplyNumberInput(const std::string& id, NumberEditIdentity expected,
		const TextInputEvent& event, std::string& error);
	// Presentation only: checked exact editor, no history/revision/proposal change.
	bool SetNumberNotice(const std::string& id, NumberEditIdentity expected,
		NumberEditNotice notice, std::string& error);
	bool ReplaceNumberSelection(const std::string& id, NumberEditIdentity expected,
		std::string_view text, std::string& error);
	// Checked command result only; no native input authority is acquired. Empty-text
	// replacements delete atomically, preserving the original undo selection.
	// A validated no-op keeps the current revision and rejected presentation.
	bool ApplyNumberOperation(const std::string& id, NumberEditIdentity expected,
		const TextEditOperation& operation, std::string& error);
	bool ApplyNumberColor(const std::string& id, NumberEditIdentity expected,
		NumberColorAction action, int swatchIndex, std::string& error);
	bool UndoNumberEdit(const std::string& id, NumberEditIdentity expected, bool redo, std::string& error);
	// Requires Valid parsing and no preedit, conflict or outstanding proposal.
	// Queues one exact double, independent of a sibling slider's step/decimals.
	bool CommitNumberEdit(const std::string& id, NumberEditIdentity expected, std::string& error);
	// Cancellation is an engine-owner operation; a supplied identity additionally
	// protects a deferred cancel. For a native binding the first cancel restores
	// stable local text and retires that binding; a later local cancel discards it.
	// The host must retire its external native document when this binding dies.
	bool CancelNumberEdit(const std::string& id, NumberEditIdentity expected = {});
	// Pure native reconciliation only. Full owner identity must match this exact
	// active Number editor and modal. The caller separately proves native queue,
	// provider and host ownership before each call and executes returned receipts.
	// No keyboard/clipboard/setting authority is conferred by these methods.
	// Bound local edits/commands/commit require explicit retirement first.
	bool AttachNumberNative(const std::string& id, NumberEditIdentity expected,
		const TextEditorIdentity& owner, NativeTextIdentity native,
		NativeTextEditorBarrier& out, std::string& error);
	bool QueryNumberNative(const std::string& id, const TextEditorIdentity& expected,
		NativeTextEditorView& out, std::string& error) const;
	// Callback/allocation-free check after foreign provider/owner observations.
	bool IsNumberNativeCurrent(const NativeTextEditorBarrier& expected) const noexcept;
	bool BeginNumberNativeCollection(const NativeTextEditorBarrier& expected,
		const NativeTextCollection& collection, NativeTextEditorBarrier& out, std::string& error);
	bool CompleteNumberNativeCollection(const NativeTextEditorBarrier& expected,
		const NativeTextCollection& collection, NativeTextEditorBarrier& out, std::string& error);
	bool ApplyNumberNative(const NativeTextEditorBarrier& expected, const NativeTextOffer& offer,
		NativeTextEditorReceipt& out, std::string& error);
	// Stage settlement before a foreign native SyncEngine call. The sealed object
	// owns every allocation; it confers no native authority and may be discarded.
	// Publish rechecks this live originating instance, exact barrier and current
	// eligibility, then installs without allocation. Copies cannot prepare/publish.
	class NativeSettlement {
	public:
		~NativeSettlement();
		NativeSettlement(const NativeSettlement&) = delete;
		NativeSettlement& operator=(const NativeSettlement&) = delete;
		const NativeTextEditorReceipt& Receipt() const;
		const NativeTextSnapshot& Presentation() const;
	private:
		NativeSettlement();
		struct Impl;
		std::unique_ptr<Impl> impl;
		friend class Interaction;
	};
	std::unique_ptr<NativeSettlement> PrepareNumberNativeSettlement(const NativeTextEditorBarrier& expected,
		std::string& error);
	bool PublishNumberNativeSettlement(NativeSettlement&, NativeTextEditorReceipt& out) noexcept;
	bool SettleNumberNative(const NativeTextEditorBarrier& expected, NativeTextEditorReceipt& out, std::string& error);
	bool RetireNumberNative(const NativeTextEditorBarrier& expected, NativeTextEditorReceipt& out, std::string& error);
	// Emergency teardown matches the original native lease and every owner field
	// except the evolving editing revision. It preserves stable text/history and
	// never allocates, refreshes eligibility or touches a replacement attachment.
	bool RetireNumberNativeExact(NativeTextIdentity, const TextEditorIdentity&) noexcept;
	NativeTextPresence QueryNumberNativePresence(NativeTextIdentity, const TextEditorIdentity&) const noexcept;
	// Process-local exact barriers, never serialized. Save alone does not retire
	// a barrier; restore/reset, inventory ABA and relevant editor changes do.
	// Query copies status/stamps only, not buffers/history. Failure preserves out.
	bool QueryNumberDrafts(NumberDraftSummary& out, std::string& error) const;
	// Validate the whole inventory before discarding any local draft. Accepted
	// readbacks and application state are unchanged; queued Number proposals die.
	bool DiscardNumberDrafts(const NumberDraftBarrier& expected, std::string& error);
	// Focus/resume one blocking draft after exact inventory + eligibility checks.
	// Never rebase a conflict or commit a value. Failure preserves interaction.
	bool FocusNumberDraft(const NumberDraftBarrier& expected, const std::string& control, std::string& error);
	ValueWidgetSnapshot CaptureWidgets() const;
	// Checked production save boundary; exceeding the aggregate draft budgets
	// fails without copying/truncating drafts or replacing out.
	bool CaptureWidgets(ValueWidgetSnapshot& out, std::string& error) const;
	bool RestoreWidgets(const ValueWidgetSnapshot& snapshot, std::string& error);
private:
	struct NumberEditor {
		NumberEditNotice notice = NumberEditNotice::None;
		TextEditBuffer buffer;
		ColorPaint activeBrush = ColorPaint::Default();
		bool brushExplicit = false;
		bool lastWasGradient = false;
		int gradientPreset = 0;
		std::string baselineText;
		double baselineValue = 0;
		NumberEditIdentity identity;
		std::uint64_t draftLifetime = 0, draftRevision = 0;
		bool conflict = false;
		bool detached = true;
		std::shared_ptr<const NativeTextEditorView> native;
	};
	struct Item {
		Control control; ControlBounds bounds; ControlState state = ControlState::Default; bool known = false;
		std::optional<ControlReadback> readback;
		std::optional<ScrollReadback> scroll;
		std::optional<double> scrollRestore;
        double choiceOffsetDp = 0;
        std::uint64_t choiceRevision = 0, choiceReveal = 0, choiceLayoutRevision = 0;
		std::optional<StateValue> pending, rejected;
		std::uint64_t proposalToken = 0, proposalStart = 0;
		std::uint64_t contextToken = 0;
		unsigned firstVisible = 0;
		std::optional<NumberEditor> number;
	};
	struct ModalScope { std::string root, restore; bool authored = false; };
	bool Within(const std::string& id, const std::string& root) const;
	bool Eligible(const std::string& id) const;
	// Eligible and able to take the focus: a prompt button (Control::focusable
	// false) answers the pointer only.
	bool Focusable(const std::string& id) const { return Eligible(id) && items.at(id).control.focusable; }
	std::string First() const;
	void Navigate(MenuInput input);
	// The eligible control after `from` in tab order (Next or Previous), and
	// the nearest one from `bounds` in a direction; empty when there is none.
	std::string Following(const std::string& from, MenuInput input) const;
	// The authored target of a move from `from`; one that cannot take focus
	// passes the move on along its own authored target, so a wrapping menu
	// skips an entry that is hidden or disabled. Empty when the chain ends.
	std::string Authored(const std::string& from, const char* name) const;
	// The scrolling list (a scrollbar's viewport) that holds `id`, or empty.
	std::string Container(const std::string& id) const;
	// Section 13.4: a directional move that enters a scrolling list from
	// outside it returns to the control last focused there, while that one
	// can still take focus; otherwise `next`.
	std::string Remembered(const std::string& next) const;
	std::string Toward(const ControlBounds& bounds, const std::string& from, MenuInput input) const;
	void Activate(const std::string& id);
	bool Propose(const std::string& id, const StateValue& value);
	Item* EditableNumber(const std::string& id, NumberEditIdentity expected, std::string& error);
	bool ChangeNumber(const std::string& id, NumberEditIdentity expected,
		const std::function<bool(TextEditBuffer&,std::string&)>& change, std::string& error);
	bool RebaseNumber(Item& item, std::string& error);
	void RetireNumber(const std::string& id, Item& item);
	void DetachNumber(const std::string& id, Item& item);
	// A detached editor holding nothing to cancel: its text is the baseline,
	// with no composition, conflict, proposal or native presentation.
	static bool IdleNumber(const Item& item);
	void DropNumberNative(const std::string& id, Item& item);
	Item* NativeNumber(const NativeTextEditorBarrier& expected, std::string& error);
	bool PublishNumberNative(const NativeTextEditorBarrier& expected, std::unique_ptr<NativeTextEditor> prepared,
		std::shared_ptr<const NativeTextEditorView> view, NumberEditor&& editor, std::string& error);
	bool NativeCollection(bool begin, const NativeTextEditorBarrier& expected,
		const NativeTextCollection& collection, NativeTextEditorBarrier& out, std::string& error);
	bool NativeCompletion(bool retire, const NativeTextEditorBarrier& expected, NativeTextEditorReceipt& out, std::string& error);
	void MoveFields(Interaction& source) noexcept;
	std::uint64_t authority = 0;
	bool candidate = false;
	NumberDraftBarrier originDrafts;
	std::optional<NativeTextEditorBarrier> originNative;
	NumberDraftBarrier parentDrafts;
	std::optional<NativeTextEditorBarrier> parentNative;
	std::unique_ptr<NativeTextEditor> nativeModel;
	std::string nativeControl;
	const StateValue& EditingValue(const Item& item) const;
	void CancelGesture();
	void ModalChanged();
	void ResolvePendingFocus();
	void OpenPopup(const std::string& id);
	void PopupNavigate(MenuInput input);
	bool OptionEligible(const Item& item, size_t index) const;
	void KeepHighlightVisible();
	void SliderKey(MenuInput input);
	// Left and right step a closed choice through its eligible options and
	// wrap, as a stock choiceDef cycles; false where it has none to step to.
	bool ChoiceKey(MenuInput input);
	void ScrollKey(MenuInput input);
	void QueueScroll(const std::string&, ScrollStep, bool drag = false);
    bool MoveChoiceScroll(const std::string&, ScrollStep, bool drag = false);
    void EndChoiceScrollGesture();
    bool PopupInputIdle() const;
	double SliderValue(const SliderSpec& spec, double fraction) const;
	void Refresh();
	void Queue(ControlAction action);
	void Cue(const std::string& node) { if (cues.size() < 64) cues.push_back({ControlCue::Kind::Activate,node}); }
	std::string document, focused, hovered, armed;
	bool pointerHeld = false, acceptHeld = false, backHeld = false, pointerArm = false, overflowed = false;
	std::map<std::string,Item> items;
	std::vector<std::string> order;
	std::map<std::string,std::string> parents;
	std::vector<ModalScope> modals;
	std::map<std::string,ModalSpec> authoredModals;
	std::uint64_t modalToken = 0;
	std::uint64_t numberEpoch = 0;
	bool modalBlocked = false, focusPending = false, pointerPresentation = false;
	std::string pendingFocus;
	// Where the focus stood when its control last turned hidden, disabled or
	// clipped: the next navigation input resumes there rather than at the
	// first control, since focus never stays on such a control (section 13.4).
	std::string lostFocus;
	ControlBounds focusBounds;
	// Each scrolling list's viewport, and the control last focused in it.
	std::set<std::string> scrollViewports;
	std::map<std::string,std::string> containerFocus;
	std::set<MenuInput> heldNavigation, blockedNavigation;
	std::vector<ControlFeedback> feedback;
	std::vector<ControlAction> actions;
	std::vector<ControlCue> cues;
	std::string dragging, popup, highlight, pointerOption, armedOption;
	std::optional<double> pointerFraction, dragPreview;
	bool popupAcceptArm = false;
    bool pointerScrollThumb = false, pointerChoiceTrack = false, choiceScrollArm = false;
    // A constrained opening starts unmeasured and stays open while it awaits
    // its first painted layout. Only a measured opening may accept an option.
    bool popupMeasured = true;
    std::uint64_t popupToken = 0;
    double scrollGrabFraction = 0;
    std::uint64_t scrollSource = 0;
    std::vector<ScrollCommand> scrollCommands;
};
} // namespace openq4::ui
