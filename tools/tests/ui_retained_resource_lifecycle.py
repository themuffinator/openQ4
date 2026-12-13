#!/usr/bin/env python3
"""Exercise the production retained-view coordinator without a renderer/game.

Runtime and host resource boundaries record calls. Registry, refresh, close,
shutdown and root-viewport routing functions are extracted without rewriting.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile
import os

from filesystem_case_segments import function_body

ROOT = Path(__file__).resolve().parents[2]

SUPPORT = r'''
#define _CRT_SECURE_NO_WARNINGS // the engine's sscanf, under the MSVC runtime
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <thread>
#include <span>
struct Event { std::string kind; int id; double time; };
static std::vector<Event> events;
static int nextId=0;
static double PresentationTime();
static void Record(const char* kind,int id=0,double time=-1) { events.push_back({kind,id,time}); }
namespace openq4::ui {
struct Viewport { int width=0,height=0; float displayScale=1,userScale=1,pixelDensityX=1,pixelDensityY=1,originX=0,originY=0,textScale=1;
    float safeLeft=0,safeTop=0,safeRight=0,safeBottom=0;
    InterfaceVariant variant=InterfaceVariant::Desktop; InterfaceDeviceClass device=InterfaceDeviceClass::Desk; bool keyboard=true,mouse=true,gamepad=false;
    int fits=0;float minimumWidth=0,minimumHeight=0;
    void FitToMinimum(float w,float h){++fits;minimumWidth=w;minimumHeight=h;}
};
struct Diagnostic { std::string pointer,message; int line=0,column=0; };
struct Input {};
struct ControlAction {};
struct RuntimeStatistics {};
class Runtime;
struct DocumentEditIdentity {};
struct DocumentEditReceipt {};
struct DocumentEditOperation {};
class DocumentEdit {public:class Prepared {};};
}
static std::vector<openq4::ui::Runtime*> runtimes;
class EngineHost {
public:
    int viewportWidth=640,viewportHeight=480,resets=0;
    float viewportX=0,viewportY=0;
    int captureWidth=0,captureHeight=0;
    bool softFocus=false;
    bool timingRequested=false;
    int begins=0,ends=0;
    void BeginRoot(){++begins;Record("root-begin");}
    void EndRoot(){++ends;Record("root-end");}
    bool warming=false,warmOk=true;int warmBegins=0,warmEnds=0;
    bool BeginWarm(int width,int height){assert(width>0 && height>0);++warmBegins;warming=warmOk;return warmOk;}
    void EndWarm(){assert(warming);warming=false;++warmEnds;}
    bool Warming() const { return warming; }
    std::uint64_t frame=1;
    std::uint64_t RenderFrame() const { return frame; }
    void Reset();
    void SetGeneratedImageProbe(bool){}
};
namespace openq4::ui {
// The parsed model a runtime holds: a renderer restart loads it again
// instead of the source text.
class Document {};
class Runtime {
public:
    class PreparedDocument {};
    bool AbortPreparedDocument() { return true; }
    bool HasActiveCanvasCallback() const { return false; }
    void RetireCanvasOwner() {}
    EngineHost& host;
    const int id=++nextId;
    bool loaded=false,failSave=false,failLoad=false,failRestore=false,failFrame=false;
    int state=0,releases=0;
    Runtime(EngineHost& owner):host(owner) { runtimes.push_back(this); }
    ~Runtime() { Shutdown(); runtimes.erase(std::find(runtimes.begin(),runtimes.end(),this)); Record("destroy",id); }
    bool IsLoaded() const { return loaded; }
    bool LoadDocument(const std::string&,const std::string&,std::vector<Diagnostic>&) {
        Record("load",id,PresentationTime()); loaded=!failLoad; state=0; ++sourceLoads; return loaded;
    }
    int sourceLoads=0,parsedLoads=0;
    std::unique_ptr<Document> CopyLoadedDocument() const { return loaded ? std::make_unique<Document>() : nullptr; }
    bool LoadDocument(const Document&,const std::string&,std::vector<Diagnostic>&) {
        Record("load",id,PresentationTime()); loaded=!failLoad; state=0; ++parsedLoads; return loaded;
    }
    bool LoadMarkup(const std::string& source,const std::string& path) {
        std::vector<Diagnostic> diagnostics; return LoadDocument(source,path,diagnostics);
    }
    bool SaveSnapshot(std::string& snapshot,std::string& error,double now) {
        assert(loaded); Record("save",id,now);
        if(failSave) { error="save failure"; return false; }
        snapshot=std::to_string(state); return true;
    }
    bool RestoreSnapshot(const std::string& snapshot,std::string& error,double now) {
        assert(loaded); Record("restore",id,now);
        if(failRestore) { error="restore failure"; return false; }
        state=std::stoi(snapshot); return true;
    }
    void ReleaseInputSources() { assert(loaded); ++releases; Record("release",id); }
    void Shutdown() { loaded=false; state=-1; Record("shutdown",id); }
    void SetReducedMotion(bool,double) { assert(loaded); }
    RuntimeStatistics Statistics() const { return {}; }
    bool Frame(const Viewport& viewport,double now) {
        assert(loaded && viewport.width==host.viewportWidth && viewport.height==host.viewportHeight);
        // Soft focus reads the view's place in the window and the window's size.
        assert(host.viewportX==viewport.originX && host.viewportY==viewport.originY);
        assert(host.captureWidth==2080 && host.captureHeight==1160 && host.softFocus);
        Record("frame",id,now);
        return !failFrame;
    }
};
}
void EngineHost::Reset() {
    for(auto* runtime:runtimes) assert(!runtime->IsLoaded());
    ++resets; Record("reset");
}
struct Renderer {
    int generation=0;
    bool running=true,uiViewport=false;
    int GetVideoRestartCount() const { return generation; }
    bool IsOpenGLRunning() const { return running; }
    bool GetUseUIViewportFor2D() const { return uiViewport; }
    void SetUseUIViewportFor2D(bool value) { uiViewport=value; }
    void FlushGui() { Record("flush"); }
    void BindRenderTexture(void*,void*) { Record("root-target"); }
    void SetColor4(float,float,float,float) {}
    int GetScreenWidth() const { return 2080; }
    int GetScreenHeight() const { return 1160; }
} renderer, *renderSystem=&renderer;
struct Common {
    void Warning(const char*,...) {}
    void Printf(const char*,...) {}
    void FatalError(const char* error) { throw std::runtime_error(error); }
} commonObject, *common=&commonObject;
struct Commands { void RemoveCommand(const char*) {} } commands, *cmdSystem=&commands;
struct WindowState {
    int vidWidth=2080,vidHeight=1160,uiViewportWidth=1920,uiViewportHeight=1080,uiViewportX=80,uiViewportY=40;
    float displayScale=1.25f,pixelDensityX=2,pixelDensityY=2;
    int safeAreaLeft=0,safeAreaTop=0,safeAreaRight=0,safeAreaBottom=0;
} engineWindowState;
struct CVar {
    float value;
    float GetFloat() const { return value; }
    bool GetBool() const { return value!=0; }
} ui_retainedDensity{0},ui_retainedScale{1.5f},ui_retainedTextScale{1.75f},ui_retainedReducedMotion{0},ui_retainedWarm{1},
  ui_retainedVRTextScale{1.25f};
// No headset presents here: the VR text floor stays out of the viewport.
struct VRSystem { bool IsActive() const { return false; } } vrSystemObject, *vrSystem=&vrSystemObject;
struct StringCVar {
    std::string value;
    const char* GetString() const { return value.c_str(); }
} ui_retainedSafeArea;
static int codePageGeneration=1;
static int LangDict_GetCodePageGeneration() { return codePageGeneration; }
'''

HELPERS = r'''
// The interface variant's resolution has its own native test; here a phone's
// signals show the viewport carries what the refresh applied.
struct { openq4::ui::InterfaceVariantTracker tracker; openq4::ui::InterfaceSignals signals; } interfaceVariantState;
static int interfaceRefreshes=0;
void RefreshInterfaceVariant() {
    ++interfaceRefreshes; interfaceVariantState.signals={}; interfaceVariantState.signals.mobileBuild=true; interfaceVariantState.signals.mouse=true;
    interfaceVariantState.tracker.Update(interfaceVariantState.signals,openq4::ui::InterfaceVariantRequest::Auto);
}
void RetainedUI_EndInitialization() { Record("end-initialization"); }
void SetApplicationOpen(bool value) { applicationOpen.store(value); }
void CancelInput(bool=false,bool=true) { Record("cancel-preview"); }
bool WindowFocused() { return true; }
static int softFocusUpdates=0;
bool UpdateSoftFocus() { ++softFocusUpdates; return true; }
static int rootProfileRecords=0;
void RecordRootProfile(std::uint64_t,std::chrono::steady_clock::time_point,double,const openq4::ui::RuntimeStatistics&,const std::string&) { ++rootProfileRecords; }
struct Owner {
    openq4::ui::Runtime* runtime=nullptr;
    int before=0,restored=0,failed=0;
};
void OwnerEvent(void* opaque,retainedUIViewEvent_t event) {
    auto& owner=*static_cast<Owner*>(opaque);
    if(event==retainedUIViewEvent_t::BeforeResourceReset) {
        assert(owner.runtime->IsLoaded()); ++owner.before; Record("before",owner.runtime->id);
    } else if(event==retainedUIViewEvent_t::Restored) {
        assert(owner.runtime->IsLoaded()); ++owner.restored; Record("restored",owner.runtime->id);
    } else {
        assert(!owner.runtime->IsLoaded()); ++owner.failed; Record("failed",owner.runtime->id);
    }
}
'''

MAIN = r'''
static size_t First(const char* kind) {
    for(size_t i=0;i<events.size();++i) if(events[i].kind==kind)return i;
    throw std::runtime_error(std::string("missing event ")+kind);
}
static size_t Last(const char* kind) {
    for(size_t i=events.size();i>0;--i) if(events[i-1].kind==kind)return i-1;
    throw std::runtime_error(std::string("missing event ")+kind);
}
static int Count(const char* kind) {
    return static_cast<int>(std::count_if(events.begin(),events.end(),[&](auto& event){return event.kind==kind;}));
}
static void CheckRefreshOrder(int saves,int restores) {
    assert(Count("save")==saves && Count("restore")==restores && Count("reset")==1);
    assert(Last("save")<First("before"));
    assert(Last("before")<First("shutdown"));
    assert(First("shutdown")<First("reset"));
    assert(First("reset")<First("load"));
    assert(Last("load")<First("restore"));
    double savedTime=-1,restoredTime=-1,lastLoadTime=-1;
    for(const auto& event:events) {
        if(event.kind=="save") {
            if(savedTime<0)savedTime=event.time;
            assert(event.time==savedTime);
        }
        if(event.kind=="load")lastLoadTime=(std::max)(lastLoadTime,event.time);
        if(event.kind=="restore") {
            if(restoredTime<0)restoredTime=event.time;
            assert(event.time==restoredTime && event.time>=lastLoadTime && event.time>=savedTime);
        }
    }
}
int main() {
    const auto initialEpoch=epoch;
    Owner left,right;
    auto* a=RetainedUI_CreateView(OwnerEvent,&left);
    auto* b=RetainedUI_CreateView(OwnerEvent,&right);
    previewView=RetainedUI_CreateView(PreviewResourceEvent,nullptr);
    runtime=RetainedUI_ViewRuntime(previewView);
    auto* previewRuntime=runtime;
    left.runtime=RetainedUI_ViewRuntime(a); right.runtime=RetainedUI_ViewRuntime(b);
    std::vector<openq4::ui::Diagnostic> diagnostics;
    assert(RetainedUI_LoadView(a,"document-a","a.rui",diagnostics));
    assert(RetainedUI_LoadView(b,"document-b","b.rui",diagnostics));
    assert(RetainedUI_LoadView(previewView,"preview","preview.rui",diagnostics));
    left.runtime->state=11; right.runtime->state=22; runtime->state=33;
    SetApplicationOpen(true);
    auto* empty=RetainedUI_CreateView(nullptr,nullptr);
    assert(epoch==initialEpoch && !RetainedUI_PrepareView(empty));
    RetainedUI_DestroyView(empty);
    const int resetsBefore=host.resets;
    const int sourceLoadsBefore=left.runtime->sourceLoads+right.runtime->sourceLoads+runtime->sourceLoads;
    events.clear(); ++renderer.generation;
    assert(RetainedUI_PrepareView(a));
    CheckRefreshOrder(3,3);
    // A renderer restart changes no document: each is loaded from the parsed
    // model it had, not parsed again from its source.
    assert(left.runtime->parsedLoads==1 && right.runtime->parsedLoads==1 && runtime->parsedLoads==1);
    assert(left.runtime->sourceLoads+right.runtime->sourceLoads+runtime->sourceLoads==sourceLoadsBefore);
    assert(host.resets==resetsBefore+1 && left.runtime->state==11 && right.runtime->state==22 && runtime->state==33);
    assert(left.runtime==RetainedUI_ViewRuntime(a) && right.runtime==RetainedUI_ViewRuntime(b) && runtime==previewRuntime);
    assert(left.before==1 && right.before==1 && left.restored==1 && right.restored==1);
    assert(left.runtime->releases==1 && right.runtime->releases==1 && runtime->releases==1);
    assert(applicationOpen.load());

    // Resource failures leave only that view unloaded. Restore and compile
    // failures exercise the same peer-independent path as snapshot failure.
    for(int failure=0;failure<3;++failure) {
        left.runtime->failSave=failure==0;
        left.runtime->failLoad=failure==1;
        left.runtime->failRestore=failure==2;
        const int peerSourceLoads=right.runtime->sourceLoads;
        events.clear(); ++languageRevision;
        assert(!RetainedUI_PrepareView(a));
        CheckRefreshOrder(3,failure==2?3:2);
        // a language change parses every document's source again
        assert(right.runtime->parsedLoads==1 && right.runtime->sourceLoads==peerSourceLoads+1);
        assert(a->failed && !left.runtime->IsLoaded() && left.failed==failure+1);
        assert(RetainedUI_PrepareView(b) && RetainedUI_PrepareView(previewView));
        assert(right.runtime->state==22 && runtime->state==33);
        assert(left.runtime==RetainedUI_ViewRuntime(a));
        left.runtime->failSave=left.runtime->failLoad=left.runtime->failRestore=false;
        assert(RetainedUI_LoadView(a,"document-a","a.rui",diagnostics));
        left.runtime->state=11;
    }
    openq4::ui::Viewport viewport;
    assert(RetainedUI_DefaultViewport(viewport));
    assert(viewport.width==1920 && viewport.originX==80 && viewport.displayScale==1.25f && viewport.userScale==1.5f);
    assert(viewport.pixelDensityX==2);
    assert(viewport.textScale==1.75f);
    assert(viewport.fits==1 && viewport.minimumWidth==640 && viewport.minimumHeight==480);
    assert(!viewport.safeLeft && !viewport.safeTop && !viewport.safeRight && !viewport.safeBottom);
    assert(interfaceRefreshes==1 && viewport.variant==openq4::ui::InterfaceVariant::Touch &&
           viewport.device==openq4::ui::InterfaceDeviceClass::Phone && !viewport.keyboard && viewport.mouse);
    // Window insets count only where they reach past the UI viewport's own
    // margin; test insets apply where they reach further; a malformed or
    // non-finite test value sets none.
    engineWindowState.safeAreaLeft=100;engineWindowState.safeAreaTop=30;engineWindowState.safeAreaBottom=90;
    ui_retainedSafeArea.value="0 0 50 nan";
    assert(RetainedUI_DefaultViewport(viewport));
    assert(viewport.safeLeft==20 && !viewport.safeTop && viewport.safeRight==50 && viewport.safeBottom==50);
    ui_retainedSafeArea.value="1 2 3";
    assert(RetainedUI_DefaultViewport(viewport) && viewport.safeLeft==20 && !viewport.safeRight);
    engineWindowState.safeAreaLeft=engineWindowState.safeAreaTop=engineWindowState.safeAreaBottom=0;ui_retainedSafeArea.value.clear();
    ui_retainedDensity.value=2.5f;
    assert(RetainedUI_DefaultViewport(viewport) && viewport.displayScale==2.5f);
    host.viewportWidth=777; host.viewportHeight=333; host.viewportX=7; host.viewportY=3;
    renderer.uiViewport=false;
    assert(RetainedUI_DrawViewRoot(a,viewport));
    viewport.width=800; viewport.height=600;
    assert(RetainedUI_DrawViewRoot(b,viewport));
    assert(host.viewportWidth==777 && host.viewportHeight==333 && host.viewportX==7 && host.viewportY==3 && !renderer.uiViewport);
    assert(softFocusUpdates==2); // Each drawn view refreshes the soft-focus capability first.
    assert(rootProfileRecords==0); // Root views are profiled only on request.
    assert(!host.timingRequested && host.begins==2 && host.ends==2);
    rootProfileFrames=1;
    assert(RetainedUI_DrawViewRoot(a,viewport) && rootProfileRecords==1);
    assert(host.timingRequested);
    rootProfileFrames=0;
    left.runtime->failFrame=true;
    assert(!RetainedUI_DrawViewRoot(a,viewport));
    assert(host.begins==4 && host.ends==4 && !host.timingRequested);
    assert(host.viewportWidth==777 && host.viewportHeight==333 && host.viewportX==7 && host.viewportY==3 && !renderer.uiViewport);
    left.runtime->failFrame=false;
    // A page drawn out of sight is a real root frame on the host's hidden
    // target, never a profiled one; it needs the warm-up on and the target.
    rootProfileFrames=1; const int profiled=rootProfileRecords;
    assert(RetainedUI_WarmViewRoot(a,viewport) && rootProfileRecords==profiled);
    assert(host.warmBegins==1 && host.warmEnds==1 && !host.warming && host.begins==5 && host.ends==5);
    rootProfileFrames=0;
    ui_retainedWarm.value=0; assert(!RetainedUI_WarmViewRoot(a,viewport) && host.warmBegins==1); ui_retainedWarm.value=1;
    host.warmOk=false; assert(!RetainedUI_WarmViewRoot(a,viewport) && host.warmEnds==1 && host.begins==5); host.warmOk=true;

    // A dirty resource generation cannot invalidate geometry already queued
    // for this front-end frame. Unchanged-generation peers still prepare.
    assert(rootSubmissionPending && RetainedUI_PrepareView(a));
    events.clear(); ++languageRevision;
    const int beforeDeferredReset=host.resets;
    assert(!RetainedUI_PrepareView(b));
    assert(events.empty() && host.resets==beforeDeferredReset);
    assert(left.runtime->IsLoaded() && right.runtime->IsLoaded() && runtime->IsLoaded());
    RetainedUI_FrameSubmitted();
    assert(RetainedUI_PrepareView(b)); CheckRefreshOrder(3,3);
    assert(host.resets==beforeDeferredReset+1);
    assert(RetainedUI_DrawViewRoot(a,viewport));
    events.clear(); ++languageRevision; ++host.frame;
    assert(RetainedUI_PrepareView(b)); CheckRefreshOrder(3,3);
    assert(!rootSubmissionPending);

    // A view destroyed inside an outer service call stays registered until the
    // call unwinds. A refresh meanwhile never saves or reloads it, but shuts it
    // down before the host resets (EngineHost::Reset asserts every runtime is).
    {
        Owner extra;
        auto* c=RetainedUI_CreateView(OwnerEvent,&extra);
        extra.runtime=RetainedUI_ViewRuntime(c);
        assert(RetainedUI_LoadView(c,"document-c","c.rui",diagnostics));
        const int pendingId=extra.runtime->id;
        events.clear();
        {
            EditCall call;
            RetainedUI_DestroyView(c);
            assert(RegisteredView(c) && !RetainedUI_ViewRuntime(c) && extra.runtime->IsLoaded());
            ++renderer.generation;
            assert(RetainedUI_PrepareView(a));
            CheckRefreshOrder(3,3);
            assert(RegisteredView(c) && !extra.runtime->IsLoaded() && extra.before==0 && extra.restored==0);
            size_t pendingShutdown=events.size();
            for(size_t i=0;i<events.size();++i) {
                if(events[i].id!=pendingId)continue;
                assert(events[i].kind=="shutdown");
                if(pendingShutdown==events.size())pendingShutdown=i;
            }
            assert(pendingShutdown<First("reset"));
        }
        assert(!RegisteredView(c) && views.size()==3 && Count("destroy")==1);
    }

    const int beforeClose=host.resets;
    Close();
    assert(views.size()==2 && runtime==nullptr && previewView==nullptr && !applicationOpen.load());
    assert(host.resets==beforeClose && left.runtime->state==11 && right.runtime->state==22);
    assert(RetainedUI_PrepareView(a) && RetainedUI_PrepareView(b));
    events.clear();
    RetainedUI_Shutdown();
    assert(Count("end-initialization")==1 && First("end-initialization")<First("shutdown"));
    assert(Last("shutdown")<First("reset") && Last("before")<First("shutdown"));
    assert(Last("reset")<First("failed"));
    assert(!left.runtime->IsLoaded() && !right.runtime->IsLoaded() && a->failed && b->failed);
    assert(RetainedUI_ViewRuntime(a)==left.runtime && RetainedUI_ViewRuntime(b)==right.runtime);
    RetainedUI_DestroyView(a); RetainedUI_DestroyView(b);
    RetainedUI_DestroyView(nullptr);
    assert(views.empty() && runtimes.empty() && epoch==initialEpoch);
    std::puts("Retained view lifecycle: shared resource barriers/clocks, isolated failures, stable owners, deferred-destroy shutdown before reset, preview close and viewport restoration passed");
}
'''


def main():
    source = (ROOT / 'src/ui/RetainedUI.cpp').read_text(encoding='utf-8')
    header = (ROOT / 'src/ui/RetainedUI.h').read_text(encoding='utf-8')
    view = source[source.index('struct retainedUIPreparedEditData;'):source.index('\nnamespace {')]
    globals_source = source[source.index('EngineHost host;'):source.index('void RecordProfile(')]
    signatures = (
        'double PresentationTime()',
        'bool RegisteredView(',
        'bool LoadViewDocument(',
        'void ReportViewDiagnostics(',
        'void PreviewResourceEvent(',
        'void Close()',
        'bool RefreshResources()',
        'retainedUIView_t* RetainedUI_CreateView(',
        'void RetainedUI_DestroyView(',
        'openq4::ui::Runtime* RetainedUI_ViewRuntime(',
        'bool RetainedUI_LoadView(',
        'bool RetainedUI_PrepareView(',
        'bool RetainedUI_DefaultViewport(',
        'double RetainedUI_PresentationTime()',
        'void RetainedUI_FrameSubmitted()',
        'bool DrawRoot(',
        'bool RetainedUI_DrawViewRoot(',
        'bool RetainedUI_WarmViewRoot(',
        'void RetainedUI_Shutdown()',
    )
    variant = (ROOT / 'src/ui/retained/InterfaceVariant.h').read_text(encoding='utf-8').replace('#pragma once', '')
    code = (SUPPORT.replace('namespace openq4::ui {', variant + '\nnamespace openq4::ui {', 1) +
            header.replace('#pragma once', '').replace('#include "retained/DocumentEdit.h"', '').replace('#include "retained/InterfaceVariant.h"', '') +
            view + globals_source + HELPERS)
    code += '\n'.join(function_body(source, signature) for signature in signatures) + MAIN
    compiler = next((found for name in ('clang++', 'g++', 'c++') if (found := shutil.which(name))), None)
    if not compiler:
        raise RuntimeError('C++ compiler required')
    (ROOT / '.tmp').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='retained-views-', dir=ROOT / '.tmp') as temp:
        test_source = Path(temp) / 'views.cpp'
        binary = Path(temp) / 'views.exe'
        test_source.write_text(code, encoding='utf-8')
        subprocess.run([compiler, '-std=c++20', str(test_source), '-o', str(binary)], cwd=temp, env={**os.environ,'TEMP':temp,'TMP':temp}, check=True)
        subprocess.run([str(binary)], cwd=temp, check=True)


if __name__ == '__main__':
    main()
