// Counted Windows edges; actual Sys_Error and Sys_PumpEvents are injected.
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>
#include <stdexcept>
#include <cstdlib>
#include <cstring>
#include <functional>
using DWORD=unsigned long;
using BOOL=int;
struct MSG {unsigned time=17,message=0;};
static constexpr int STD_ERROR_HANDLE=-12,FAST_FAIL_FATAL_APP_EXIT=7,PM_NOREMOVE=0,PM_REMOVE=1,WM_QUIT=0x12;
static std::vector<std::string> calls,stderrText;
static bool owned=false,retired=true,terminateSucceeds=true,writeSucceeds=true,interactive=true;
static unsigned tests=0;
static std::function<void()> onRetire;
static std::string diagnostic;
#define CHECK(...) do{++tests;if(!(__VA_ARGS__)){std::fprintf(stderr,"FAIL pump line %d: %s\n",__LINE__,#__VA_ARGS__);std::exit(1);}}while(false)
static std::size_t At(const char* call){return static_cast<std::size_t>(std::find(calls.begin(),calls.end(),call)-calls.begin());}
static bool NativeInput_OwnsPump()noexcept{return owned;}
static bool NativeInput_FatalRetire()noexcept{calls.emplace_back("retire");auto callback=std::exchange(onRetire,nullptr);if(callback)callback();return retired;}
static int GetStdHandle(int){calls.emplace_back("stderr");return 3;}
static int GetCurrentProcess(){calls.emplace_back("current-process");return 4;}
static bool WriteFile(int handle,const char* message,DWORD length,DWORD*,void*){CHECK(handle==3&&length<=2048);calls.emplace_back("write");diagnostic.assign(message,length);stderrText.push_back(diagnostic);return writeSucceeds;}
// The async tic thread stops before the console and the fatal record take the text.
static void Sys_StopAsyncThread(){calls.emplace_back("stop-async");}
// An unattended run (a CI runner, a service, no console window) has no user to close a window.
static bool Sys_IsNonInteractiveErrorEnvironment(){return !interactive;}
[[noreturn]] static void ExitProcess(unsigned code){CHECK(code==1);calls.emplace_back("exit");throw 4;}
static void Conbuf_FlushPending(){calls.emplace_back("conbuf-flush");}
static bool TerminateProcess(int handle,unsigned code){CHECK(handle==4&&code==1);calls.emplace_back("terminate");if(terminateSucceeds)throw 1;return false;}
[[noreturn]] static void TestFastFail(int code){CHECK(code==FAST_FAIL_FATAL_APP_EXIT);calls.emplace_back("failfast");throw 2;}
struct idStr{static void vsnPrintf(char* out,std::size_t size,const char* fmt,va_list args){std::vsnprintf(out,size,fmt,args);}};
static void Conbuf_AppendText(const char* text){calls.emplace_back("conbuf");diagnostic+=text;}
static void Sys_WriteFatalRecord(const char*){calls.emplace_back("fatal-record");}
static void Win_SetErrorText(const char*){calls.emplace_back("window-error");}
static void Sys_ShowConsole(int,bool){calls.emplace_back("show");}
static void timeEndPeriod(int){calls.emplace_back("timer");}
static void Sys_ShutdownInput(){calls.emplace_back("shutdown");}
static void GLimp_Shutdown(){calls.emplace_back("GLshutdown");}
static void Sys_DestroyConsole(){calls.emplace_back("destroy");}
static BOOL GetMessage(MSG*,void*,int,int){calls.emplace_back("get-message");return 0;} // WM_QUIT: the user closed the window
static bool PeekMessage(MSG*,void*,int,int,int){calls.emplace_back("peek-message");return false;}
static void TranslateMessage(MSG*){calls.emplace_back("translate");}
static void DispatchMessage(MSG*){calls.emplace_back("dispatch");}
static bool Sys_SDL_PumpEvents(){calls.emplace_back("SDL-pump");return true;}
struct Common {[[noreturn]] void Quit(){calls.emplace_back("quit");throw 3;}} instance,*common=&instance;
struct Render {bool IsOpenGLRunning(){calls.emplace_back("renderer");return false;}} render,*renderSystem=&render;
struct {int sysMsgTime=0;} win32;
#define USE_SDL3 1
// PRODUCTION_METHODS
int main(){
 for(bool succeeds:{false,true})for(bool write:{false,true}){calls.clear();retired=false;terminateSucceeds=succeeds;writeSucceeds=write;
  std::string large(5000,'x');int ended=0;try{Sys_Error(large.c_str());}catch(int value){ended=value;}
  CHECK(ended==(succeeds?1:2));CHECK(calls.size()==(succeeds?5u:6u));CHECK(calls[0]=="retire"&&calls[1]=="stderr"&&calls[2]=="write"&&calls[3]=="current-process"&&calls[4]=="terminate");if(!succeeds)CHECK(calls.back()=="failfast");}
 calls.clear();retired=true;int ended=0;try{Sys_Error("original %s","failure");}catch(int value){ended=value;}
 CHECK(ended==4);CHECK(calls.front()=="retire"&&calls[1]=="stop-async"&&calls[2]=="conbuf");
 // The fatal record is saved once the console holds the message, before the window shows it.
 CHECK(calls[3]=="conbuf"&&calls[4]=="fatal-record"&&At("fatal-record")<At("window-error"));
 CHECK(At("window-error")<At("show")&&At("show")<At("get-message")&&At("get-message")<calls.size());
 // Closing the error window ends the process with a failure code, not through engine shutdown.
 CHECK(calls[calls.size()-2]=="destroy"&&calls.back()=="exit");
 for(const auto& c:calls)CHECK(c!="write"&&c!="terminate"&&c!="failfast"&&c!="quit");
 // Unattended, the full message goes to standard error and the process ends at once: no window waits.
 calls.clear();stderrText.clear();interactive=false;ended=0;try{Sys_Error("unattended %d",7);}catch(int value){ended=value;}
 interactive=true;CHECK(ended==4&&(stderrText==std::vector<std::string>{"unattended 7","\r\n"}));
 CHECK(calls[1]=="stop-async"&&At("fatal-record")<At("write")&&calls[calls.size()-2]=="destroy"&&calls.back()=="exit");
 for(const auto& c:calls)CHECK(c!="window-error"&&c!="show"&&c!="get-message"&&c!="terminate"&&c!="failfast"&&c!="quit");
 // Owned, the pump collects nothing. Console text queued by other threads still
 // flushes: output on the console's own thread, as every print there already
 // is, which collects no messages.
 calls.clear();owned=true;Sys_PumpEvents();CHECK((calls==std::vector<std::string>{"conbuf-flush"}));
 calls.clear();owned=false;Sys_PumpEvents();CHECK((calls==std::vector<std::string>{"conbuf-flush","SDL-pump","peek-message"}));
 for(bool released:{false,true}){calls.clear();diagnostic.clear();retired=released;terminateSucceeds=true;
  char format[32]="before %s",argument[32]="original";
  onRetire=[&]{std::memcpy(format,"after %s",sizeof("after %s"));std::memcpy(argument,"replacement",sizeof("replacement"));};
  int diagnosticEnd=0;try{Sys_Error(format,argument);}catch(int value){diagnosticEnd=value;}
  CHECK(diagnosticEnd==(released?4:1));CHECK(diagnostic==(released?"before original\n":"before original"));
 }
 std::printf("Native pump/fatal edges: %u checks\n",tests);
}
