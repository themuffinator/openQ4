// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#include "StallSampler.h"

#if defined( _WIN32 ) && defined( _M_X64 )

#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

constexpr int MaxFrames = 64;
constexpr size_t StackCopyBytes = 1u << 20;
constexpr size_t MaxSamplesPerStall = 1024;
constexpr size_t MaxStalls = 512;
constexpr double SampleIntervalMsec = 4.0;

struct Sample {
	int count = 0;
	DWORD64 pc[MaxFrames];
};

struct Stall {
	double start = 0, end = 0;
	std::vector<Sample> samples;
};

double NowMsec() {
	return std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}

struct Sampler {
	std::mutex mutex;
	std::thread worker;
	std::atomic<bool> stop{ false };
	std::atomic<double> lastPresent{ 0 };
	HANDLE thread = nullptr;
	DWORD threadId = 0;
	const NT_TIB *tib = nullptr;
	DWORD64 stackHigh = 0;
	double threshold = 50, begin = 0;
	std::vector<Stall> stalls;
	Stall current;
	bool inStall = false;
	std::vector<unsigned char> copy;
};
std::mutex samplerLifecycleMutex;
std::atomic<Sampler *> sampler{ nullptr };
std::atomic<bool> samplerAtExitRegistered{ false };

void FinishStallLocked( Sampler &s, double end ) {
	if ( !s.inStall ) {
		return;
	}
	s.current.end = end;
	if ( s.stalls.size() < MaxStalls ) {
		s.stalls.push_back( std::move( s.current ) );
	} else {
		auto shortest = std::min_element( s.stalls.begin(), s.stalls.end(), []( const Stall &a, const Stall &b ) {
			return a.end - a.start < b.end - b.start;
		} );
		if ( shortest->end - shortest->start < s.current.end - s.current.start ) {
			*shortest = std::move( s.current );
		}
	}
	s.current = Stall();
	s.inStall = false;
}

static void RebaseCopiedReg( DWORD64 &r, DWORD64 lo, DWORD64 hi, DWORD64 base ) {
	if ( r >= lo && r < hi ) {
		r = r - lo + base;
	}
}

static void RebaseCopiedContext( CONTEXT &ctx, DWORD64 lo, DWORD64 hi, DWORD64 base ) {
	RebaseCopiedReg( ctx.Rbp, lo, hi, base );
	RebaseCopiedReg( ctx.Rbx, lo, hi, base );
	RebaseCopiedReg( ctx.Rsi, lo, hi, base );
	RebaseCopiedReg( ctx.Rdi, lo, hi, base );
	RebaseCopiedReg( ctx.R12, lo, hi, base );
	RebaseCopiedReg( ctx.R13, lo, hi, base );
	RebaseCopiedReg( ctx.R14, lo, hi, base );
	RebaseCopiedReg( ctx.R15, lo, hi, base );
}

// Guarded in a POD-only helper so SEH protects the sampler thread if a corrupt
// frame pointer or deep stack outside the 1 MB copy causes RtlVirtualUnwind to
// touch an invalid address.
static bool UnwindCopiedStack( CONTEXT &ctx, DWORD64 lo, DWORD64 hi, DWORD64 base, size_t size, Sample &out ) {
	__try {
		ctx.Rsp = base;
		RebaseCopiedContext( ctx, lo, hi, base );
		out.count = 0;
		while ( out.count < MaxFrames ) {
			const DWORD64 pc = ctx.Rip;
			if ( pc == 0 ) {
				break;
			}
			out.pc[out.count++] = pc;
			if ( ctx.Rsp < base || ctx.Rsp + 8 > base + size ) {
				break;
			}
			const DWORD64 prevRsp = ctx.Rsp;
			DWORD64 imageBase = 0;
			PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry( pc, &imageBase, nullptr );
			if ( entry != nullptr ) {
				PVOID handlerData = nullptr;
				DWORD64 establisher = 0;
				RtlVirtualUnwind( UNW_FLAG_NHANDLER, imageBase, pc, entry, &ctx, &handlerData, &establisher, nullptr );
			} else {
				ctx.Rip = *reinterpret_cast<const DWORD64 *>( ctx.Rsp );
				ctx.Rsp += 8;
			}
			// Values restored from the copied stack are original-stack addresses.
			RebaseCopiedContext( ctx, lo, hi, base );
			if ( ctx.Rsp < base || ctx.Rsp >= base + size || ctx.Rsp <= prevRsp ) {
				break;
			}
		}
		return out.count > 0;
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return out.count > 0;
	}
}

// SEH-guarded stack copy while target thread is suspended so a guard page or
// shrunk stack cannot fault and leave the main thread suspended permanently.
static size_t SafeCopySuspendedStack( void *dst, DWORD64 rsp, size_t bytes ) {
	__try {
		std::memcpy( dst, reinterpret_cast<const void *>( rsp ), bytes );
		return bytes;
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return 0;
	}
}

// Unwinds a copy of the sampled thread's stack taken while it was suspended.
// Nothing here may take a lock the sampled thread could hold, so the thread is
// resumed before any unwind-table lookup runs.
bool Capture( Sampler &s, Sample &out ) {
	if ( SuspendThread( s.thread ) == static_cast<DWORD>( -1 ) ) {
		return false;
	}
	CONTEXT ctx;
	std::memset( &ctx, 0, sizeof( ctx ) );
	ctx.ContextFlags = CONTEXT_FULL;
	const bool haveContext = GetThreadContext( s.thread, &ctx ) != FALSE;
	size_t size = 0;
	const DWORD64 rsp = ctx.Rsp;
	const DWORD64 stackLow = ( s.tib != nullptr ) ? reinterpret_cast<DWORD64>( s.tib->StackLimit ) : 0;
	if ( haveContext && stackLow != 0 && rsp >= stackLow && rsp < s.stackHigh ) {
		const size_t desired = static_cast<size_t>( ( std::min<DWORD64> )( s.stackHigh - rsp, s.copy.size() ) );
		size = SafeCopySuspendedStack( s.copy.data(), rsp, desired );
	}
	ResumeThread( s.thread );
	if ( !haveContext || size < 8 ) {
		return false;
	}

	const DWORD64 lo = rsp, hi = rsp + size, base = reinterpret_cast<DWORD64>( s.copy.data() );
	return UnwindCopiedStack( ctx, lo, hi, base, size, out );
}

void Run( Sampler *s ) {
	while ( !s->stop.load( std::memory_order_acquire ) ) {
		Sleep( 1 );
		const double last = s->lastPresent.load( std::memory_order_acquire );
		const double now = NowMsec();
		if ( now - last < s->threshold ) {
			continue;
		}
		{
			std::lock_guard<std::mutex> lock( s->mutex );
			if ( s->inStall && !s->current.samples.empty() && now - s->current.end < SampleIntervalMsec ) {
				continue;
			}
		}
		Sample sample;
		if ( !Capture( *s, sample ) ) {
			continue;
		}
		std::lock_guard<std::mutex> lock( s->mutex );
		// A frame presented while this sample was taken: it belongs to no stall.
		if ( s->lastPresent.load( std::memory_order_acquire ) != last ) {
			continue;
		}
		if ( !s->inStall ) {
			s->current = Stall();
			s->current.start = last;
			s->inStall = true;
		}
		s->current.end = now;
		if ( s->current.samples.size() < MaxSamplesPerStall ) {
			s->current.samples.push_back( sample );
		}
	}
}

void StopSampler( Sampler *s ) {
	if ( s == nullptr ) {
		return;
	}
	s->stop.store( true, std::memory_order_release );
	if ( s->worker.joinable() ) {
		s->worker.join();
	}
	if ( s->thread != nullptr ) {
		CloseHandle( s->thread );
		s->thread = nullptr;
	}
}

void SamplerAtExitCleanup() {
	std::lock_guard<std::mutex> lifecycleLock( samplerLifecycleMutex );
	Sampler *s = sampler.exchange( nullptr, std::memory_order_acq_rel );
	if ( s != nullptr ) {
		StopSampler( s );
		delete s;
	}
}

// dbghelp is loaded on demand and only ever used from the reporting thread.
struct Symbols {
	typedef BOOL ( WINAPI *SymInitialize_t )( HANDLE, PCSTR, BOOL );
	typedef DWORD ( WINAPI *SymSetOptions_t )( DWORD );
	typedef BOOL ( WINAPI *SymFromAddr_t )( HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO );
	typedef BOOL ( WINAPI *SymGetSearchPath_t )( HANDLE, PSTR, DWORD );
	SymFromAddr_t fromAddr = nullptr;
	bool tried = false, ready = false;
	std::unordered_map<DWORD64, std::pair<DWORD64, std::string>> cache;

	bool Init() {
		if ( tried ) {
			return ready;
		}
		tried = true;
		HMODULE dll = LoadLibraryA( "dbghelp.dll" );
		if ( dll == nullptr ) {
			return false;
		}
		auto init = reinterpret_cast<SymInitialize_t>( GetProcAddress( dll, "SymInitialize" ) );
		auto options = reinterpret_cast<SymSetOptions_t>( GetProcAddress( dll, "SymSetOptions" ) );
		auto getSearchPath = reinterpret_cast<SymGetSearchPath_t>( GetProcAddress( dll, "SymGetSearchPath" ) );
		fromAddr = reinterpret_cast<SymFromAddr_t>( GetProcAddress( dll, "SymFromAddr" ) );
		if ( init == nullptr || options == nullptr || fromAddr == nullptr ) {
			FreeLibrary( dll );
			return false;
		}
		char exe[MAX_PATH] = {};
		const DWORD exeLen = GetModuleFileNameA( nullptr, exe, MAX_PATH );
		std::string path;
		if ( exeLen > 0 && exeLen < MAX_PATH ) {
			std::string dir( exe, exeLen );
			const size_t slash = dir.find_last_of( "\\/" );
			if ( slash != std::string::npos ) {
				dir = dir.substr( 0, slash );
				path = dir + ";" + dir + "\\baseoq4";
			}
		}
		options( SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME | SYMOPT_NO_PROMPTS | SYMOPT_FAIL_CRITICAL_ERRORS );
		ready = init( GetCurrentProcess(), path.empty() ? nullptr : path.c_str(), TRUE ) != FALSE;
		if ( !ready && GetLastError() == ERROR_INVALID_PARAMETER && getSearchPath != nullptr ) {
			char existingPath[64] = {};
			ready = getSearchPath( GetCurrentProcess(), existingPath, static_cast<DWORD>( sizeof( existingPath ) ) ) != FALSE;
		}
		return ready;
	}

	// The function containing pc: its start address (the aggregation key) and
	// "module!name".
	const std::pair<DWORD64, std::string> &Resolve( DWORD64 pc ) {
		auto found = cache.find( pc );
		if ( found != cache.end() ) {
			return found->second;
		}
		char module[MAX_PATH] = "?";
		HMODULE handle = nullptr;
		if ( GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCSTR>( pc ), &handle ) && handle != nullptr ) {
			char full[MAX_PATH] = {};
			GetModuleFileNameA( handle, full, MAX_PATH );
			const char *slash = std::strrchr( full, '\\' );
			idStr::snPrintf( module, sizeof( module ), "%s", slash != nullptr ? slash + 1 : full );
			char *dot = std::strrchr( module, '.' );
			if ( dot != nullptr ) {
				*dot = '\0';
			}
		}
		std::pair<DWORD64, std::string> result( pc, std::string( module ) + "!" );
		alignas( SYMBOL_INFO ) unsigned char buffer[sizeof( SYMBOL_INFO ) + 512];
		SYMBOL_INFO *symbol = reinterpret_cast<SYMBOL_INFO *>( buffer );
		std::memset( buffer, 0, sizeof( buffer ) );
		symbol->SizeOfStruct = sizeof( SYMBOL_INFO );
		symbol->MaxNameLen = 511;
		DWORD64 displacement = 0;
		if ( ready && fromAddr( GetCurrentProcess(), pc, &displacement, symbol ) ) {
			result.first = symbol->Address;
			std::string name( symbol->Name );
			if ( name.size() > 72 ) {
				name = name.substr( 0, 72 ) + "~";
			}
			result.second += name;
		} else {
			char hex[32];
			idStr::snPrintf( hex, sizeof( hex ), "+%llx", static_cast<unsigned long long>( handle != nullptr
				? pc - reinterpret_cast<DWORD64>( handle ) : pc ) );
			result.second += hex;
		}
		return cache.emplace( pc, std::move( result ) ).first->second;
	}
};
Symbols symbols;

} // namespace

bool Sys_StallSampler_Supported( void ) {
	return true;
}

void Sys_StallSampler_Begin( double thresholdMsec ) {
	std::lock_guard<std::mutex> lifecycleLock( samplerLifecycleMutex );
	if ( !samplerAtExitRegistered.exchange( true, std::memory_order_acq_rel ) ) {
		std::atexit( SamplerAtExitCleanup );
	}
	Sampler *prev = sampler.exchange( nullptr, std::memory_order_acq_rel );
	if ( prev != nullptr ) {
		StopSampler( prev );
		delete prev;
	}
	Sampler *next = new Sampler();
	next->threshold = ( std::max )( 5.0, thresholdMsec );
	next->begin = NowMsec();
	next->lastPresent.store( next->begin );
	next->copy.resize( StackCopyBytes );
	next->tib = reinterpret_cast<const NT_TIB *>( NtCurrentTeb() );
	next->stackHigh = reinterpret_cast<DWORD64>( next->tib->StackBase );
	next->threadId = GetCurrentThreadId();
	if ( !DuplicateHandle( GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &next->thread,
			THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0 ) ) {
		delete next;
		return;
	}
	next->worker = std::thread( Run, next );
	sampler.store( next, std::memory_order_release );
}

void Sys_StallSampler_Presented( void ) {
	if ( sampler.load( std::memory_order_acquire ) == nullptr ) {
		return;
	}
	std::lock_guard<std::mutex> lifecycleLock( samplerLifecycleMutex );
	Sampler *s = sampler.load( std::memory_order_acquire );
	if ( s == nullptr || s->threadId != GetCurrentThreadId() ) {
		return;
	}
	const double now = NowMsec();
	std::lock_guard<std::mutex> lock( s->mutex );
	FinishStallLocked( *s, now );
	s->lastPresent.store( now, std::memory_order_release );
}

void Sys_StallSampler_Report( int maxStalls, const char *focus, void ( *emit )( const char *line, void *context ), void *context ) {
	std::vector<Stall> stalls;
	double begin = 0.0;
	{
		std::lock_guard<std::mutex> lifecycleLock( samplerLifecycleMutex );
		Sampler *s = sampler.exchange( nullptr, std::memory_order_acq_rel );
		if ( s == nullptr ) {
			return;
		}
		StopSampler( s );
		FinishStallLocked( *s, NowMsec() );
		stalls = std::move( s->stalls );
		begin = s->begin;
		delete s;
	}
	if ( stalls.empty() || emit == nullptr ) {
		return;
	}
	std::sort( stalls.begin(), stalls.end(), []( const Stall &a, const Stall &b ) {
		return a.end - a.start > b.end - b.start;
	} );
	symbols.Init();
	{
		// Across every stall: the functions most samples were inside, which
		// names the work behind many short stalls that no single one shows.
		// With a focus, only samples inside a function whose name contains it
		// count, and the list goes deeper.
		const bool focused = focus != nullptr && focus[0] != '\0';
		std::unordered_map<DWORD64, int> inclusive;
		size_t total = 0;
		std::vector<DWORD64> seen;
		for ( const Stall &stall : stalls ) {
			for ( const Sample &sample : stall.samples ) {
				if ( focused ) {
					bool inside = false;
					for ( int i = 0; i < sample.count && !inside; ++i ) {
						inside = symbols.Resolve( sample.pc[i] ).second.find( focus ) != std::string::npos;
					}
					if ( !inside ) {
						continue;
					}
				}
				++total;
				seen.clear();
				for ( int i = 0; i < sample.count; ++i ) {
					const DWORD64 fn = symbols.Resolve( sample.pc[i] ).first;
					if ( std::find( seen.begin(), seen.end(), fn ) == seen.end() ) {
						seen.push_back( fn );
						inclusive[fn]++;
					}
				}
			}
		}
		std::vector<std::pair<int, DWORD64>> ranked;
		for ( auto &entry : inclusive ) {
			// Everything a stall sits under (the frame loop, the load itself)
			// says nothing; keep what at most half the samples share.
			if ( focused || entry.second * 2 <= static_cast<int>( total ) ) {
				ranked.emplace_back( entry.second, entry.first );
			}
		}
		std::sort( ranked.rbegin(), ranked.rend() );
		std::string line = std::string( focused ? "LOADING_STALL_FOCUS focus=" : "LOADING_STALL_HOT" ) +
			( focused ? focus : "" ) + " samples=" + std::to_string( total ) + " top=";
		for ( size_t i = 0; i < ranked.size() && i < ( focused ? 48u : 24u ); ++i ) {
			char share[16];
			idStr::snPrintf( share, sizeof( share ), " %d%%", total ? ranked[i].first * 100 / static_cast<int>( total ) : 0 );
			line += ( i ? ", " : "" ) + symbols.Resolve( ranked[i].second ).second + share;
		}
		line += "\n";
		emit( line.c_str(), context );
	}
	maxStalls = ( std::max )( 0, maxStalls );
	if ( static_cast<int>( stalls.size() ) > maxStalls ) {
		stalls.resize( maxStalls );
	}
	for ( const Stall &stall : stalls ) {
		const size_t n = stall.samples.size();
		// Inclusive share and mean depth from the root of every function.
		struct Count { int samples = 0; double depth = 0; const std::string *name = nullptr; };
		std::unordered_map<DWORD64, Count> counts;
		std::unordered_map<DWORD64, int> leaves;
		for ( const Sample &sample : stall.samples ) {
			std::vector<DWORD64> seen;
			for ( int i = 0; i < sample.count; ++i ) {
				const auto &fn = symbols.Resolve( sample.pc[i] );
				if ( i == 0 ) {
					leaves[fn.first]++;
				}
				if ( std::find( seen.begin(), seen.end(), fn.first ) != seen.end() ) {
					continue;
				}
				seen.push_back( fn.first );
				Count &c = counts[fn.first];
				c.samples++;
				c.depth += sample.count - i;
				c.name = &fn.second;
			}
		}
		std::vector<Count> path;
		for ( auto &entry : counts ) {
			if ( entry.second.samples * 2 >= static_cast<int>( n ) ) {
				Count c = entry.second;
				c.depth /= c.samples;
				path.push_back( c );
			}
		}
		std::sort( path.begin(), path.end(), []( const Count &a, const Count &b ) { return a.depth < b.depth; } );
		std::string line;
		char head[160];
		idStr::snPrintf( head, sizeof( head ), "LOADING_STALL msec=%.1f at=+%.0f samples=%zu path=",
			stall.end - stall.start, stall.start - begin, n );
		line = head;
		const size_t keep = 9;
		for ( size_t i = path.size() > keep ? path.size() - keep : 0; i < path.size(); ++i ) {
			line += *path[i].name;
			if ( i + 1 < path.size() ) {
				line += " > ";
			}
		}
		std::vector<std::pair<int, DWORD64>> leafList;
		for ( auto &entry : leaves ) {
			leafList.emplace_back( entry.second, entry.first );
		}
		std::sort( leafList.rbegin(), leafList.rend() );
		line += " | leaf=";
		for ( size_t i = 0; i < leafList.size() && i < 2; ++i ) {
			char share[16];
			idStr::snPrintf( share, sizeof( share ), " %d%%", n ? leafList[i].first * 100 / static_cast<int>( n ) : 0 );
			line += ( i ? ", " : "" ) + symbols.Resolve( leafList[i].second ).second + share;
		}
		line += "\n";
		emit( line.c_str(), context );
	}
}

#else

bool Sys_StallSampler_Supported( void ) {
	return false;
}
void Sys_StallSampler_Begin( double ) {
}
void Sys_StallSampler_Presented( void ) {
}
void Sys_StallSampler_Report( int, const char *, void ( * )( const char *, void * ), void * ) {
}

#endif
