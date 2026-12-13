#!/usr/bin/env python3
"""Exercise the shared production view effects with a controlled game clock."""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SUPPORT = r'''
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
template<class T> T Max(T a,T b){return std::max(a,b);}
template<class T> T Min(T a,T b){return std::min(a,b);}
static constexpr float DEG2RAD(float d){return d*3.14159265358979f/180.0f;}
struct idMath {
 static float ClampFloat(float a,float b,float v){return std::clamp(v,a,b);}
 static float Exp(float f){return std::exp(f);}
 static float Tan(float f){return std::tan(f);}
 static float Fabs(float f){return std::fabs(f);}
};
// idlib's vector and matrix, reduced to what the lens uses (idVec3 * idVec3 is the dot product).
struct idVec3 {
 float x=0,y=0,z=0;
 idVec3 operator-(const idVec3&o)const{return {x-o.x,y-o.y,z-o.z};}
 float operator*(const idVec3&o)const{return x*o.x+y*o.y+z*o.z;}
};
struct idMat3 {
 idVec3 mat[3]{{1,0,0},{0,1,0},{0,0,1}};
 const idVec3& operator[](int i)const{return mat[i];}idVec3& operator[](int i){return mat[i];}
};
// RenderWorld.h renderView_t: the fields the view effects read.
struct renderView_t {idVec3 vieworg;idMat3 viewaxis;float fov_x=90.0f,fov_y=60.0f;bool asymmetricFov=false;};
struct idStr {
 std::string s; idStr(const char* v):s(v){}
 void StripFileExtension(){auto i=s.rfind('.');if(i!=s.npos)s.resize(i);}
 void StripPath(){auto i=s.find_last_of("/\\");if(i!=s.npos)s=s.substr(i+1);}
 static int Icmp(const char*a,const char*b){std::string x(a),y(b);for(auto&c:x)c=std::tolower(c);for(auto&c:y)c=std::tolower(c);return x.compare(y);}
 int Icmp(const char*b)const{return Icmp(s.c_str(),b);}
};
struct idVec4 {float v[4];float operator[](int i)const{return v[i];}};
struct idCamera {const char* name="cin_opening";const char* GetName()const{return name;}};
struct Vehicle {const char* GetName()const{return "mcc2_playerBed";}};
struct Controller {Vehicle vehicle;Vehicle* GetVehicle(){return &vehicle;}};
struct Player {
 int health=100;bool spectating=false,inBed=false,strogg=false;float wheel=0;Controller controller;
 bool guiFocus=false;idVec3 guiPoint; // Player.h: focusType == FOCUS_GUI with focusUI, at focusGuiPoint
 bool killerFocus=false;idVec3 killerPoint;
 float GetWeaponWheelBlend(){return wheel;}bool IsInVehicle(){return inBed;}bool IsStrogg()const{return strogg;}
 bool GetFocusGuiPoint(idVec3& point)const{if(!guiFocus)return false;point=guiPoint;return true;}
 bool GetDeathKillerFocus(idVec3& point)const{if(!killerFocus)return false;point=killerPoint;return true;}
 Controller& GetVehicleController(){return controller;}
};
struct Game {
 bool isMultiplayer=false;int time=1000;const char* map="game/airdefense1";idCamera* camera=nullptr;
 const char* GetMapName(){return map;}idCamera* GetCamera(){return camera;}
 template<class...T>void Printf(const char*,T...){}
} gameLocal;
struct Cvars {
 std::map<std::string,bool> values{{"ui_retained",true},{"ui_retainedSoftFocus",true}};
 bool GetCVarBool(const char*k){return values[k];}
} cv;
auto* cvarSystem=&cv;
struct idUserInterface {
 std::map<std::string,float> state;int draws=0,stateChanges=0;
 void SetStateFloat(const char*k,float v){state[k]=v;}
 void StateChanged(int){++stateChanges;}void Redraw(int){++draws;}
};
struct Manager {
 int loads=0,frees=0;
 idUserInterface* FindGui(const char*,bool,bool){++loads;return new idUserInterface;}
 void DeAlloc(idUserInterface*g){++frees;delete g;}
} manager;
auto* uiManager=&manager;
// RenderSystem.h, as declared there.
static const int VIEW_DOF_FOCUS_VIEW_WEAPON = 1 << 0;
static const int VIEW_DOF_SHARP_VIEW_WEAPON = 1 << 1;
typedef struct renderViewDepthOfField_s {
 float amount = 0.0f;
 int flags = 0;
 float focusDistance = 0.0f;
 float fStop = 2.8f;
 float focalLength = 0.0f;
 float focusRange = 0.0f;
 float maxBlur = 0.0f;
} renderViewDepthOfField_t;
struct RenderSystem {
 bool available=true;float amount=-1;int flags=0;float focus=0;renderViewDepthOfField_t last;
 bool SetViewDepthOfField(const renderViewDepthOfField_t& d){last=d;amount=d.amount;flags=d.flags;focus=d.focusDistance;return d.amount<=.001f||available;}
} renderer;
auto* renderSystem=&renderer;
// VRSystem.h: whether a headset is presenting the view.
struct idVRSystem {bool active=false;bool IsActive()const{return active;}} vr;
idVRSystem* vrSystem=&vr;
struct idPlayerView {
 Player* player=nullptr;idUserInterface* presentationFx=nullptr;
 int deathFxStart=-1,recoveryFxUntil=0,crashFxStart=-1,crashFxDuration=0,crashWakeStage=0;
 bool recoverySequence=false,crashFxClosing=false,wheelSceneFocus=false,deathSceneFocus=false;
 float guiFocusBlend=0,guiFocusDistance=0;int guiFocusTime=-1;
 float deathFocusDofBlend=0,deathFocusDofDistance=0;
 float deathFocusScreenX=0.5f,deathFocusScreenY=0.5f;
 float lastViewFxState[17]={};bool lastViewFxValid=false;
 ~idPlayerView();void ResetRetainedViewEffects();void RetainedRecoveryFade(const idVec4&,int);
 // Subtitle state is covered by audio_subtitles.py; here only who clears it counts.
 int subtitleResets=0;void ResetSubtitles(){++subtitleResets;}
 void DrawRetainedViewEffects(bool wheelOnly=false);
 void RequestViewDepthOfField(bool allowed,const renderView_t& view,const renderViewDepthOfField_t& scene);
 float value(const char*k){return presentationFx?presentationFx->state[k]:0;}
};
'''
CHECKS = r'''
int main(){
 Player p;idPlayerView v;v.player=&p;
 v.DrawRetainedViewEffects();assert(manager.loads==0);
 p.health=0;v.DrawRetainedViewEffects();
 // Impact shock and visor brackets wake immediately on death without visor slip.
 gameLocal.time+=100;v.DrawRetainedViewEffects();
 assert(v.value("death_shock")>.7f && v.value("death_pulse")==0 && v.presentationFx->state.count("death_fault")==0 &&
  v.value("death_visor")>0 && v.value("death_strogg")==0 && v.value("death_fallback")==0 && v.value("death_defocus")==1);
 gameLocal.time+=220;v.DrawRetainedViewEffects();
 assert(v.value("death_focus")>.99f && v.value("death_shock")>0 && v.value("death_tunnel")<.01f);
 // First dying heartbeat beat peaks around 580 ms.
 gameLocal.time+=260;v.DrawRetainedViewEffects();
 assert(v.value("death_pulse")>.7f);
 // Settled death: grade & tunnel full, transient pulses/shocks retired, and
 // repeated settled frames skip StateChanged so retained replay stays warm.
 gameLocal.time+=2140;v.DrawRetainedViewEffects();
 assert(v.value("death_amount")==1 && v.value("death_focus")==0 && v.value("death_shock")==0 && v.value("death_tunnel")==1 &&
  v.value("death_pulse")==0 && v.value("death_visor")>.2f && v.value("death_visor")<.3f);
 const int settledChanges=v.presentationFx->stateChanges;
 gameLocal.time+=16;v.DrawRetainedViewEffects();
 assert(v.presentationFx->stateChanges==settledChanges);
 // Each frame's GUI pass follows with the wheel-only submission; closed, it
 // writes nothing, so the next frame's full pass still skips StateChanged.
 v.DrawRetainedViewEffects(true);gameLocal.time+=16;v.DrawRetainedViewEffects();
 assert(v.presentationFx->stateChanges==settledChanges);
 // Strogg flag and soft-focus fallback propagate cleanly.
 p.strogg=true;cv.values["ui_retainedSoftFocus"]=false;v.DrawRetainedViewEffects();
 assert(v.value("death_strogg")==1 && v.value("death_fallback")==1);
 p.strogg=false;cv.values["ui_retainedSoftFocus"]=true;v.DrawRetainedViewEffects();
 assert(v.value("death_strogg")==0 && v.value("death_fallback")==0);
 // Wheel submission clears the scene-specific states in the shared document.
 p.wheel=1;v.DrawRetainedViewEffects(true);
 assert(v.value("wheel_amount")==1 && v.value("death_amount")==0 && v.value("death_tunnel")==0 && v.value("death_pulse")==0);
 assert(v.value("wheel_blur")==1);
 // A headset never blurs the world behind the wheel.
 vr.active=true;v.DrawRetainedViewEffects(true);assert(v.value("wheel_amount")==1 && v.value("wheel_blur")==0);
 vr.active=false;v.DrawRetainedViewEffects(true);assert(v.value("wheel_blur")==1);
 // The renderer's depth of field focuses the view weapon in place of the blur.
 const renderViewDepthOfField_t none{};renderViewDepthOfField_t lens{};lens.amount=.5f;lens.focusDistance=200;
 renderView_t flat{},headset{};headset.asymmetricFov=true;
 v.RequestViewDepthOfField(true,flat,lens);v.DrawRetainedViewEffects(true);
 assert(renderer.amount==1 && renderer.flags==VIEW_DOF_FOCUS_VIEW_WEAPON && v.wheelSceneFocus);
 assert(v.value("wheel_amount")==1 && v.value("wheel_blur")==0);
 // A headset eye, a declined pass or a hidden view keeps the blur and asks for nothing.
 v.RequestViewDepthOfField(true,headset,lens);v.DrawRetainedViewEffects(true);
 assert(renderer.amount==0 && !v.wheelSceneFocus && v.value("wheel_blur")==1);
 renderer.available=false;v.RequestViewDepthOfField(true,flat,none);v.DrawRetainedViewEffects(true);
 assert(renderer.amount==1 && !v.wheelSceneFocus && v.value("wheel_blur")==1);
 renderer.available=true;v.RequestViewDepthOfField(false,flat,none);assert(renderer.amount==0 && !v.wheelSceneFocus);
 // With the wheel closed a map script's lens goes through untouched.
 p.wheel=0;v.RequestViewDepthOfField(true,flat,lens);
 assert(renderer.amount==.5f && renderer.flags==0 && renderer.focus==200 && !v.wheelSceneFocus);
 {
  // A focused in-world screen becomes the focus plane of a thin 50 mm f/2 lens.
  // It runs on game time, in steps of at most 100 ms, and wins over a script's lens.
  renderViewDepthOfField_t script{};script.amount=.7f;script.focusDistance=500;script.fStop=8;
  const auto near=[](float a,float b,float e){return std::fabs(a-b)<=e;};
  const auto isScript=[&]{const auto& d=renderer.last;return d.amount==.7f && d.flags==0 && d.focusDistance==500 && d.fStop==8;};
  const auto isScreen=[&]{const auto& d=renderer.last;return d.flags==VIEW_DOF_SHARP_VIEW_WEAPON && d.focalLength==50 && d.fStop==2 && d.maxBlur==12;};
  const auto step=[&](int ms,const renderView_t& view=renderView_t{}){gameLocal.time+=ms;v.RequestViewDepthOfField(true,view,script);};
  step(0);assert(isScript() && !v.wheelSceneFocus);
  // The screen is 100 units down the view axis; the sideways offset does not count.
  p.guiFocus=true;p.guiPoint={100,30,0};step(0);assert(isScript());
  step(50);step(50);const float early=renderer.last.amount;assert(isScreen() && early>0 && early<.5f);
  step(0);assert(renderer.last.amount==early); // a paused game holds the lens
  step(50);step(50);assert(isScreen() && renderer.last.amount>.85f && renderer.last.amount<.95f);
  step(50);assert(isScreen() && renderer.last.amount>.999f && !v.wheelSceneFocus); // in over 0.25 s
  assert(near(renderer.last.focusDistance,100,.001f) && renderer.last.focusRange==24); // 0.3 x 100, clamped to 24
  // Focus pulls toward a new distance instead of jumping, and the kept-sharp range follows it.
  p.guiPoint={50,0,0};step(100);assert(renderer.last.focusDistance>50.5f && renderer.last.focusDistance<99);
  for(int i=0;i<30;++i)step(100);
  assert(near(renderer.last.focusDistance,50,.01f) && near(renderer.last.focusRange,15,.01f));
  p.guiPoint={10,0,0};for(int i=0;i<30;++i)step(100);
  assert(near(renderer.last.focusDistance,10,.01f) && renderer.last.focusRange==8); // clamped to 8
  // Distance is measured from the eye along its axis, never closer than 4 units.
  renderView_t moved{};moved.vieworg={-30,0,0};for(int i=0;i<30;++i)step(100,moved);
  assert(near(renderer.last.focusDistance,40,.01f) && near(renderer.last.focusRange,12,.01f));
  p.guiPoint={-50,0,0};for(int i=0;i<30;++i)step(100);assert(near(renderer.last.focusDistance,4,.01f));
  p.guiPoint={100,0,0};for(int i=0;i<30;++i)step(100);
  // The weapon wheel wins over the screen; closing it hands focus straight back.
  p.wheel=1;step(50);
  assert(renderer.last.amount==1 && renderer.last.flags==VIEW_DOF_FOCUS_VIEW_WEAPON && renderer.last.focusDistance==0 && v.wheelSceneFocus);
  p.wheel=0;step(50);assert(isScreen() && renderer.last.amount>.999f && !v.wheelSceneFocus);
  // Looking away eases it out over 0.4 s, after which the script's lens returns.
  p.guiFocus=false;for(int i=0;i<4;++i)step(50);
  assert(isScreen() && near(renderer.last.amount,.5f,.02f) && near(renderer.last.focusDistance,100,.01f));
  for(int i=0;i<3;++i)step(50);assert(isScreen() && renderer.last.amount>0);
  step(50);step(50);assert(isScript());
  // A long frame advances it by at most 100 ms.
  p.guiFocus=true;step(1000);assert(isScreen() && near(v.guiFocusBlend,.4f,.001f));
  for(int i=0;i<3;++i)step(100);assert(renderer.last.amount>.999f);
  // A headset view drops it at once and asks for no depth of field at all.
  step(50,headset);assert(renderer.last.amount==0 && v.guiFocusBlend==0);
  step(50);assert(isScreen() && renderer.last.amount<.2f); // and it eases in again afterwards
  for(int i=0;i<5;++i)step(50);
  // A spectator, or a view that declines the effects, gets no screen lens: the script's passes.
  p.spectating=true;step(50);assert(isScript() && v.guiFocusBlend==0);p.spectating=false;
  for(int i=0;i<5;++i)step(50);assert(isScreen());
  gameLocal.time+=50;v.RequestViewDepthOfField(false,flat,script);assert(isScript() && v.guiFocusBlend==0);
  p.guiFocus=false;step(50);assert(isScript());
 }
 p.wheel=0;p.health=100;v.DrawRetainedViewEffects();assert(v.deathFxStart==-1);
 for(const char* setting:{"ui_retainedReducedMotion","ui_reducedFlashing"}){
  cv.values[setting]=true;p.health=0;v.DrawRetainedViewEffects();gameLocal.time+=320;v.DrawRetainedViewEffects();
  assert(v.value("death_focus")==0 && v.value("death_shock")==0 && v.value("death_pulse")==0 && v.value("death_amount")>0);
  p.health=100;v.DrawRetainedViewEffects();cv.values[setting]=false;
 }
 // MP death focuses DoF onto the killer's depth, projects their screen UV, and
 // suppresses redundant 2D defocus while hardware DoF is active.
 gameLocal.isMultiplayer=true;p.health=0;p.killerFocus=true;p.killerPoint={200,-40,20};
 v.DrawRetainedViewEffects();
 gameLocal.time+=100;v.RequestViewDepthOfField(true,flat,none);v.DrawRetainedViewEffects();
 assert(v.deathSceneFocus && std::fabs(renderer.last.focusDistance-200)<1.0f && renderer.last.focalLength==65 &&
  v.value("death_defocus")==0 && v.value("death_focus_x")>.55f && v.value("death_focus_y")>.55f);
 // The lens fades in over game time: another frame within the same tic holds it.
 {const float blend=v.deathFocusDofBlend;v.RequestViewDepthOfField(true,flat,none);
  assert(v.deathFocusDofBlend==blend && blend>.5f && blend<.6f && v.deathSceneFocus);}
 // When hardware DoF is unavailable, the 2D optical shader takes over around the killer's UV.
 renderer.available=false;gameLocal.time+=50;v.RequestViewDepthOfField(true,flat,none);v.DrawRetainedViewEffects();
 assert(!v.deathSceneFocus && v.value("death_defocus")==1 && v.value("death_focus_x")>.55f);
 renderer.available=true;p.killerFocus=false;
 gameLocal.time+=500;v.RequestViewDepthOfField(true,flat,none);v.DrawRetainedViewEffects();assert(v.value("death_focus")>0);
 // A killer found within a tic still engages the lens on its first frame.
 p.killerFocus=true;v.RequestViewDepthOfField(true,flat,none);
 assert(v.deathSceneFocus && v.deathFocusDofBlend>0 && v.deathFocusDofBlend<.1f);
 p.killerFocus=false;v.RequestViewDepthOfField(true,flat,none);assert(!v.deathSceneFocus && v.deathFocusDofBlend==0);
 gameLocal.time=1;v.DrawRetainedViewEffects();assert(v.deathFxStart==1);
 gameLocal.isMultiplayer=false;p.health=100;v.RequestViewDepthOfField(true,flat,none);v.DrawRetainedViewEffects();
 idCamera camera;gameLocal.camera=&camera;
 const idVec4 wake{{0,0,0,0}},black{{0,0,0,1}},white{{1,1,1,0}};
 // Only the correct map, camera, colour and game mode arm waking effects.
 gameLocal.map="game/other";v.RetainedRecoveryFade(wake,2300);assert(v.crashFxStart==-1);
 gameLocal.map="game/airdefense1";camera.name="cin_camera_intro_cin_1";v.RetainedRecoveryFade(wake,2300);assert(v.crashFxStart==-1);
 camera.name="cin_opening";gameLocal.isMultiplayer=true;v.RetainedRecoveryFade(wake,2300);assert(v.crashFxStart==-1);
 gameLocal.isMultiplayer=false;v.RetainedRecoveryFade(white,2300);assert(v.crashFxStart==-1);
 v.RetainedRecoveryFade(black,100);assert(v.crashFxStart==-1);
 // Three authored wakes, two blackouts: progressive recovery, binocular drift
 // suppressed in calm mode, and zero draws once clear.
 float wake1Drift=0,wake3Drift=0;
 for(int i=0;i<3;++i){
  v.RetainedRecoveryFade(wake,2300);v.DrawRetainedViewEffects();
  assert(v.value("crash_focus")==1 && v.value("crash_lids")==1 && v.value("crash_drift")>0 && v.value("death_amount")==0);
  if(i==0) wake1Drift=v.value("crash_drift");
  if(i==2) wake3Drift=v.value("crash_drift");
  gameLocal.time+=2500;v.DrawRetainedViewEffects();const float normal=v.value("crash_focus");
  assert(v.value("crash_drift")>0);
  cv.values["ui_retainedReducedMotion"]=true;v.DrawRetainedViewEffects();assert(v.value("crash_focus")<normal && v.value("crash_drift")==0);cv.values["ui_retainedReducedMotion"]=false;
  cv.values["ui_reducedFlashing"]=true;v.DrawRetainedViewEffects();assert(v.value("crash_focus")<normal && v.value("crash_drift")==0);cv.values["ui_reducedFlashing"]=false;
  gameLocal.time+=2200;const int draws=v.presentationFx->draws;v.DrawRetainedViewEffects();assert(v.presentationFx->draws==draws);
  if(i<2){v.RetainedRecoveryFade(black,100);gameLocal.time+=50;v.DrawRetainedViewEffects();assert(v.value("crash_lids")>0 && v.value("crash_lids")<1);gameLocal.time+=2100;}
 }
 assert(wake3Drift < wake1Drift);
 v.RetainedRecoveryFade(wake,2300);gameLocal.camera=nullptr;v.DrawRetainedViewEffects();assert(v.crashFxStart==-1 && v.crashWakeStage==0);
 const int subtitleResets=v.subtitleResets;
 gameLocal.camera=&camera;v.RetainedRecoveryFade(wake,2300);v.ResetRetainedViewEffects();assert(v.crashFxStart==-1 && v.crashWakeStage==0 && !v.presentationFx);
 assert(v.subtitleResets==subtitleResets+1);
 // Switched off or spectating, each frame drops the effects but leaves the
 // subtitles' document and paging alone: subtitles draw whatever the interface.
 v.RetainedRecoveryFade(wake,2300);cv.values["ui_retained"]=false;v.DrawRetainedViewEffects();v.DrawRetainedViewEffects();assert(v.crashFxStart==-1);
 cv.values["ui_retained"]=true;v.RetainedRecoveryFade(wake,2300);p.spectating=true;v.DrawRetainedViewEffects();assert(v.crashFxStart==-1);p.spectating=false;
 assert(v.subtitleResets==subtitleResets+1);
 // Existing treatment recovery remains isolated and consumes the final bed exit.
 gameLocal.camera=nullptr;gameLocal.map="game/mcc_2";p.inBed=true;v.RetainedRecoveryFade(white,2000);
 v.DrawRetainedViewEffects();assert(v.value("recovery_amount")==1 && v.value("crash_focus")==0);
 p.inBed=false;v.RetainedRecoveryFade(white,2000);assert(!v.recoverySequence);
 std::puts("retained view effects: death, MP killer DoF, wheel focus, screen focus, accessibility, wake sequence, cleanup and treatment passed");
}
'''


def main():
    compiler = next((shutil.which(c) for c in ('clang++', 'g++', 'c++') if shutil.which(c)), None)
    if not compiler:
        raise RuntimeError('C++ compiler required')
    temporary = ROOT / '.tmp'
    temporary.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='view-effects-', dir=temporary) as directory:
        source = Path(directory) / 'effects.cpp'
        binary = Path(directory) / 'effects.exe'
        production = (ROOT / 'src/game/gamesys/RetainedViewEffects.inl').as_posix()
        source.write_text(SUPPORT + f'\n#include "{production}"\n' + CHECKS, encoding='utf-8')
        subprocess.run([compiler, '-std=c++17', str(source), '-o', str(binary)], cwd=ROOT, check=True)
        subprocess.run([str(binary)], cwd=ROOT, check=True)


if __name__ == '__main__':
    main()
