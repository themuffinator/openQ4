// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
// Native multi-threaded contract tests for engine thread ownership hand-off
// (Sys_AdoptEventDispositionThread and openq4::ui::Runtime::AdoptCanvasThread).

#include "src/sys/EventDisposition.h"
#include "src/sys/EventQueueContinuity.h"
#include "src/ui/retained/Runtime.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void Check( bool cond, const char *msg ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", msg );
		++g_failures;
	}
}

class NullRetainedHost final : public openq4::ui::Host {
public:
	bool ReadFile( const std::string &, std::string & ) override { return false; }
	std::string Translate( const std::string &text ) override { return text; }
	bool ReadCVar( const std::string &, size_t, openq4::ui::StateValue & ) override { return false; }
	void Log( bool, const std::string & ) override {}
	std::uintptr_t LoadMaterial( const std::string &, int &width, int &height ) override {
		width = 0;
		height = 0;
		return 0;
	}
	void Draw( const std::vector<openq4::ui::Vertex> &, const std::vector<int> &, std::uintptr_t ) override {}
	std::uint64_t RenderFrame() const override { return 1; }
	bool BeginLayer( std::uint32_t, int, int ) override { return false; }
	void CompositeLayer( std::uint32_t, std::uint32_t, float, const openq4::ui::Bounds & ) override {}
	void MaskLayer( std::uint32_t, std::uint32_t, const openq4::ui::Bounds & ) override {}
	void EndLayer( std::uint32_t ) override {}
	openq4::ui::FontMetrics GetFontMetrics( const std::string &, int ) override { return {}; }
	openq4::ui::Glyph GetGlyph( const std::string &, int, std::uint32_t ) override { return {}; }
};

void TestEventDispositionThreadAdoption() {
	// Unbound disposition refuses adoption cleanly.
	Check( !Sys_AdoptEventDispositionThread(), "unbound event disposition must refuse adoption" );

	// Bind on thread A (simulating UIKit main-thread init) and keep thread A
	// alive across adoption so pthread_t reuse cannot alias thread IDs on POSIX.
	std::uint64_t boundEpoch = 0;
	std::atomic<bool> threadABound{ false };
	std::atomic<bool> releaseThreadA{ false };
	std::thread threadA( [&]() {
		boundEpoch = Sys_BindEventDispositionThread();
		Check( boundEpoch != 0, "thread A bind returns non-zero epoch" );
		Check( Sys_EventDispositionBoundThread(), "thread A owns bound disposition" );
		Check( Sys_EventDispositionEpoch() == boundEpoch, "thread A sees bound epoch" );
		threadABound.store( true, std::memory_order_release );
		while ( !releaseThreadA.load( std::memory_order_acquire ) ) {
			std::this_thread::yield();
		}
		Check( !Sys_EventDispositionBoundThread(), "thread A no longer owns disposition after thread B adopted" );
	} );
	while ( !threadABound.load( std::memory_order_acquire ) ) {
		std::this_thread::yield();
	}

	// Main test thread is NOT thread A before adoption.
	Check( !Sys_EventDispositionBoundThread(), "foreign thread is not bound owner before adoption" );
	Check( Sys_EventDispositionEpoch() == 0, "foreign thread sees zero epoch before adoption" );

	// Adopt on thread B (simulating dedicated 16 MB mobile engine thread).
	{
		std::thread threadB( [&]() {
			Check( !Sys_EventDispositionBoundThread(), "thread B not bound before adoption" );
			Check( Sys_AdoptEventDispositionThread(), "thread B adoption succeeds" );
			Check( Sys_EventDispositionBoundThread(), "thread B owns disposition after adoption" );
			Check( Sys_EventDispositionEpoch() == boundEpoch, "thread B preserves original epoch" );

			// Verify retirement works on the adopting thread.
			Check( Sys_RetireEventDispositionThread(), "thread B can retire adopted disposition" );
			Check( Sys_EventDispositionEpoch() == 0, "retired epoch becomes zero" );
			Check( Sys_EventDispositionBoundThread(), "thread B retains bound identity after retirement" );
		} );
		threadB.join();
	}
	releaseThreadA.store( true, std::memory_order_release );
	threadA.join();

	// Re-verify main thread still does not hold ownership after thread B adopted.
	Check( !Sys_EventDispositionBoundThread(), "original non-adopting thread does not own disposition" );
}

void TestRetainedRuntimeCanvasThreadAdoption() {
	NullRetainedHost host;

	// Create and initialize Runtime on thread A (main-thread RetainedUI_Init)
	// and keep thread A alive while thread B adopts so pthread_t cannot alias.
	std::unique_ptr<openq4::ui::Runtime> runtime;
	std::atomic<bool> threadAReady{ false };
	std::atomic<bool> releaseThreadA{ false };
	std::thread threadA( [&]() {
		runtime = std::make_unique<openq4::ui::Runtime>( host );
		Check( runtime->Initialize(), "thread A initializes runtime services" );
		Check( !runtime->HasActiveCanvasCallback(), "thread A owns newly constructed canvas" );
		threadAReady.store( true, std::memory_order_release );
		while ( !releaseThreadA.load( std::memory_order_acquire ) ) {
			std::this_thread::yield();
		}
		Check( runtime->HasActiveCanvasCallback(), "thread A locked out after thread B adopted canvas" );
	} );
	while ( !threadAReady.load( std::memory_order_acquire ) ) {
		std::this_thread::yield();
	}

	Check( runtime != nullptr, "runtime constructed on thread A" );
	// From a different thread, HasActiveCanvasCallback() returns true (foreign thread lock-out).
	Check( runtime->HasActiveCanvasCallback(), "foreign thread blocked before canvas adoption" );

	// Adopt on thread B (engine worker thread).
	{
		std::atomic<bool> retired{ false };
		std::atomic<bool> shutDownNow{ false };
		std::thread threadB( [&]() {
			Check( runtime->HasActiveCanvasCallback(), "thread B blocked before canvas adoption" );
			Check( runtime->AdoptCanvasThread(), "thread B adopts runtime canvas" );
			Check( !runtime->HasActiveCanvasCallback(), "thread B owns canvas after adoption" );
			Check( runtime->CanvasIdentity().revision != 0, "thread B sees live canvas identity" );

			// Retiring owner prevents further adoption on another thread.
			runtime->RetireCanvasOwner();
			retired.store( true, std::memory_order_release );
			while ( !shutDownNow.load( std::memory_order_acquire ) ) {
				std::this_thread::yield();
			}

			// The adopting thread, as the retiring owner, tears the runtime down.
			Check( runtime->Statistics().activeContexts == 1, "adopted runtime holds its context" );
			runtime->Shutdown();
			Check( runtime->Statistics().activeContexts == 0, "the adopting thread tears the runtime down" );
		} );
		while ( !retired.load( std::memory_order_acquire ) ) {
			std::this_thread::yield();
		}
		// Retired canvas must refuse adoption on any thread.
		Check( !runtime->AdoptCanvasThread(), "retired canvas refuses subsequent adoption" );
		shutDownNow.store( true, std::memory_order_release );
		threadB.join();
	}
	releaseThreadA.store( true, std::memory_order_release );
	threadA.join();

	// The canvas stays retired; this thread does not own it, so Shutdown is a no-op.
	Check( !runtime->AdoptCanvasThread(), "shut-down canvas still refuses adoption" );
	runtime->Shutdown();
}

} // namespace

int main() {
	TestEventDispositionThreadAdoption();
	TestRetainedRuntimeCanvasThreadAdoption();
	if ( g_failures != 0 ) {
		std::fprintf( stderr, "EngineThreadAdoptionTest FAILED (%d failure(s))\n", g_failures );
		return EXIT_FAILURE;
	}
	std::printf( "EngineThreadAdoptionTest PASS\n" );
	return EXIT_SUCCESS;
}
