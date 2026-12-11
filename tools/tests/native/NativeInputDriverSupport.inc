// Counted engine edges. The sink/effect bodies inserted below are production.
#include <atomic>
#include <cstdarg>
#include <cstdio>
static std::vector<std::string> effects;
static bool RetainedUI_IsOpen(){return false;}
struct idKeyInput {
    static bool down[K_LAST_KEY];
    static void PreliminaryKeyEvent(int,bool);
    static void PreliminaryMouseEvent(int,int){effects.push_back("pre-mouse");}
    static void PreliminaryJoystickEvent(int){effects.push_back("pre-joystick");}
    static bool IsDown(int key){return down[key];}
    static int GetUsercmdAction(int){return 1;}
    static void ExecKeyBinding(int){effects.push_back("binding");}
    // The summary card's Next Game reads the fire binding; no card covers a menu here.
    static bool KeyIsBoundTo(int,const char*){return false;}
};
bool idKeyInput::down[K_LAST_KEY]={};
struct KeySlot{bool& down;};
static constexpr int MAX_KEYS=K_LAST_KEY;
static bool Key_IsControllerKey(int){return false;}
// No headset: a pointer key is the desktop mouse's (VRSystem.cpp).
static bool VR_HasInputFocus(){return false;}
static int key_lastInputFamily=0;static constexpr int KEY_INPUT_FAMILY_CONTROLLER=1,KEY_INPUT_FAMILY_DESKTOP=2;
struct KeySlots{bool operator!=(std::nullptr_t)const{return true;}KeySlot operator[](int key){return {idKeyInput::down[key]};}} keys;
struct Commands {
    unsigned executions=0,buffers=0;
    std::function<void()> callback;
    void ExecuteCommandBuffer(){++executions;}
    void BufferCommandText(int,const char*){++buffers;auto call=std::move(callback);if(call)call();}
} commandObject,*cmdSystem=&commandObject;
static constexpr int CMD_EXEC_APPEND=0;
using idStr=std::string;
static unsigned sessionDeliveries=0,scrollSyncs=0,applicationDispatches=0;
static bool RetainedUI_ProcessEvent(const sysEvent_t*){return false;}
static unsigned retainedFrames=0;
static void RetainedUI_FrameInput(){++retainedFrames;}
class idUserInterface {public:const char* HandleEvent(const sysEvent_t*,int);};
static idUserInterface guiEndpoint;
enum escReply_t {ESC_IGNORE,ESC_GUI,ESC_MAIN};
struct GameEndpoint {
    unsigned calls=0;escReply_t reply=ESC_IGNORE;std::function<void()> callback;
    escReply_t HandleESC(idUserInterface** gui){++calls;*gui=&guiEndpoint;auto call=std::move(callback);if(call)call();return reply;}
};
struct ConsoleEndpoint {
    std::function<void()> callback,closeCallback;bool consumes=false,active=false;
    bool Active() const{return active;}
    void Close(){auto call=std::move(closeCallback);if(call)call();}
    bool ProcessEvent(const sysEvent_t*,bool){auto call=std::move(callback);if(call)call();return consumes;}
} consoleObject,*console=&consoleObject;
class idSessionLocal {
public:
    idUserInterface* guiActive=&guiEndpoint;idUserInterface* guiTest=nullptr;
    // ui_retained home screens present only in RetainedHomeFunctionKeys; elsewhere MenuEvent keeps its legacy route.
    idUserInterface* guiRetainedHome=nullptr;idUserInterface* guiMainMenu=nullptr;
    bool RetainedHomeInputBlocked() const{return false;}
    // The Single Player sub-page change is covered by the retained screens suite.
    bool RetainedSubpageEvent(const sysEvent_t*){return false;}
    // So is the CONTROLS page's wait for a key.
    bool RetainedControlsKey(const sysEvent_t*){return false;}
    bool OnScreenKeyboardEvent(const sysEvent_t*){return false;}
    // So is the pointer carried from one menu screen to the next.
    void CarryMenuPointer(){}void MoveBlockedMenuPointer(idUserInterface*,const sysEvent_t*){}
    // So is the multiplayer card, which never covers a menu here.
    idUserInterface* guiRetainedMultiplayer=nullptr;bool RetainedMultiplayerCovers() const{return false;}
    bool RetainedSummaryChatEvent(const sysEvent_t*){return false;}
    bool RetainedSummaryCovers() const{return false;}void HandleRetainedMultiplayerRequest(idUserInterface*,const char*){}
    // So is the on-screen keyboard over the console (PAD-05), which is not up here.
    bool oskConsole=false;
    bool mapSpawned=true;GameEndpoint* game=nullptr;std::function<void()> callback;
    unsigned setGuiCalls=0,startMenuCalls=0;
    bool ProcessEvent(const sysEvent_t*);void MenuEvent(const sysEvent_t*);
    bool IsDemoPlaybackActive(){return false;}
    void OpenDemoMenu(bool){}void SetGUI(idUserInterface* gui,void*){++setGuiCalls;guiActive=gui;}
    void StartMenu(){++startMenuCalls;}void TestGUI(const char*){guiTest=nullptr;}
    void DispatchCommand(idUserInterface*,const char*){++applicationDispatches;}
} sessionObject,*session=&sessionObject;
const char* idUserInterface::HandleEvent(const sysEvent_t* event,int) {
    effects.push_back("session-"+std::to_string(event->evValue));++sessionDeliveries;
    auto call=std::move(sessionObject.callback);if(call)call();return "";
}
static bool UI_DispatchApplicationActions(idUserInterface*,const char*,bool&){++applicationDispatches;return true;}
static bool HandleMainMenuSettingsScrollInput(idUserInterface*,int){return false;}
static void SyncMainMenuSettingsScrollPages(idUserInterface*){++scrollSyncs;}
static constexpr int UB_WEAPONWHEEL=8,UB_QUICKCHAT=9,UB_MAX_BUTTONS=128;
// UsercmdGen.cpp's local radial selector cvars: no selector opens here.
static struct {int GetInteger()const{return 0;}} ui_radialOwner;
static struct {void SetBool(bool){}} ui_radialCancel,ui_radialStickActive;
// FlushMainThreadEffects formats a deferred scoreboard scroll.
static const char* va(const char* format,...){
    static char buffer[256];va_list args;va_start(args,format);std::vsnprintf(buffer,sizeof(buffer),format,args);va_end(args);return buffer;
}
// The fixture resets the generator by assignment, so its atomics copy their value.
template<class T> struct CopyableAtomic : std::atomic<T> {
    using std::atomic<T>::atomic;
    CopyableAtomic(const CopyableAtomic& other):std::atomic<T>(other.load()){}
    CopyableAtomic& operator=(const CopyableAtomic& other){this->store(other.load());return *this;}
};
struct usercmd_t {int duplicateCount=0;};
class idUsercmdGenLocal {
public:
    void Mouse();void MouseEvent(int,int);void Keyboard();void Key(int,bool);
    void NativeInputChanged() noexcept;
    void NativeInputSource(std::uint64_t,std::uint64_t,std::uint64_t,unsigned,int,bool) noexcept;
    bool NativeKeyBlocked(int)const noexcept;bool Inhibited();
    usercmd_t GetDirectUsercmd();
    void InitCurrent(){++initializations;}
    void Joystick(){++joysticks;}
    void MakeCurrent(){++simulations;}
    void ResetMouseFilter(){++filters;}
    void MouseProbe(){} // in_presentationViewProbe adds no device events
    void SetButtonAction(int action,bool down){buttonState[action]+=down?1:-1;}
    // Off the main thread effects wait for the next main-thread usercmd build;
    // before Init every thread counts as main. IsMainThread and
    // FlushMainThreadEffects are production.
    CopyableAtomic<std::thread::id> mainThreadId{std::thread::id()};
    CopyableAtomic<int> pendingRadialStickActive{-1},pendingScoreboardScrollRows{0};
    CopyableAtomic<bool> pendingRadialCancel{false},cachedJoystickInvertLook{false};
    /*IS_MAIN_THREAD*/
    void FlushMainThreadEffects();
    unsigned initializations=0,joysticks=0,simulations=0,filters=0;
    bool keyState[K_LAST_KEY]={},directButtonState[UB_MAX_BUTTONS]={},retainedKeyBlocked[K_LAST_KEY]={};
    bool retainedDirectBlocked[UB_MAX_BUTTONS]={},nativeUnknownKeyBlocked[K_LAST_KEY]={};
    struct nativeHeldSource_t {std::uint64_t route=0,window=0,device=0;unsigned source=0;int key=0;bool down=false;} nativeHeldSources[512];
    bool nativeSourceExhausted=false;
    int buttonState[UB_MAX_BUTTONS]={},joystickAxis[8]={},keyAction[K_LAST_KEY]={};
    int inhibitCommands=0,mouseDx=0,mouseDy=0,continuousMouseX=0,continuousMouseY=0,mouseButton=0;
    bool mouseDown=false;usercmd_t cmd;
} localUsercmdGen;
idEventLoop* eventLoop=nullptr;
