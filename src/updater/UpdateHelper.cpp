/*
===========================================================================

openQ4 updater helper
Copyright (C) 2026 DarkMatter Productions

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

/*
===============================================================================

	openQ4-updater_<arch>: applies an update the game has already downloaded,
	verified and unpacked, then starts the game again.

		openQ4-updater_<arch> --apply <install>/.update [--wait-pid <pid>]

	The game starts a copy of this program from .update/ and quits. Windows
	cannot replace a running executable or a loaded library, so the files are
	swapped only once the game has exited. Each replaced file is moved to
	.update/backup/ before its new copy moves in; if any step fails, every
	step taken so far is undone in reverse and the install is left as it was.
	The outcome goes to .update/result.txt, which the restarted game reports
	in the player's language. This program shows nothing itself, except the
	game-supplied message when the game cannot be started again.

	It has no network access and links nothing from the engine.

===============================================================================
*/

#include "UpdatePlan.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

#if defined( _WIN32 )
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace openq4::update;

namespace {

static constexpr int WAIT_FOR_GAME_SECONDS = 120;
static constexpr int MOVE_RETRY_MILLISECONDS = 10000;

fs::path FromUtf8( const std::string &text ) {
	return fs::path( std::u8string( reinterpret_cast<const char8_t *>( text.data() ), text.size() ) );
}

std::string ToUtf8( const fs::path &path ) {
	const std::u8string text = path.u8string();
	return std::string( reinterpret_cast<const char *>( text.data() ), text.size() );
}

class Log {
public:
	void Open( const fs::path &path ) {
		stream.open( path, std::ios::binary | std::ios::app );
	}
	void Close() {
		if ( stream.is_open() ) {
			stream.flush();
			stream.close();
		}
	}
	void Line( const std::string &text ) {
		char stamp[ 32 ] = "";
		const std::time_t now = std::time( nullptr );
		std::tm local {};
#if defined( _WIN32 )
		localtime_s( &local, &now );
#else
		localtime_r( &now, &local );
#endif
		std::strftime( stamp, sizeof( stamp ), "%Y-%m-%d %H:%M:%S", &local );
		if ( stream ) {
			stream << stamp << "  " << text << "\n";
			stream.flush();
		}
	}
private:
	std::ofstream stream;
};

Log logFile;

bool ReadText( const fs::path &path, std::string &text ) {
	static constexpr std::size_t MAX_PLAN_TEXT_BYTES = 4 * 1024 * 1024;
	text.clear();
	std::ifstream stream( path, std::ios::binary );
	if ( !stream ) {
		return false;
	}
	char buffer[ 4096 ];
	while ( stream ) {
		const std::size_t remaining = MAX_PLAN_TEXT_BYTES - text.size();
		const std::size_t toRead = remaining < sizeof( buffer ) ? remaining : sizeof( buffer );
		if ( toRead == 0 ) {
			text.clear();
			return false;
		}
		stream.read( buffer, static_cast<std::streamsize>( toRead ) );
		const std::streamsize got = stream.gcount();
		if ( got > 0 ) {
			text.append( buffer, static_cast<std::size_t>( got ) );
			if ( text.size() >= MAX_PLAN_TEXT_BYTES ) {
				text.clear();
				return false;
			}
		}
		if ( stream.eof() ) {
			break;
		}
	}
	return !stream.bad();
}

bool MoveWithRetry( const fs::path &from, const fs::path &to, std::string &error );

bool WriteText( const fs::path &path, const std::string &text ) {
	const fs::path temporary = fs::path( path ).concat( ".partial" );
	std::error_code ec;
	{
		std::ofstream stream( temporary, std::ios::binary | std::ios::trunc );
		if ( !stream || ( !text.empty() && !stream.write( text.data(), static_cast<std::streamsize>( text.size() ) ) ) ) {
			stream.close();
			fs::remove( temporary, ec );
			return false;
		}
		stream.flush();
		stream.close();
		if ( !stream ) {
			fs::remove( temporary, ec );
			return false;
		}
	}
	std::string moveError;
	if ( !MoveWithRetry( temporary, path, moveError ) ) {
		fs::remove( temporary, ec );
		return false;
	}
	return true;
}

bool ParseWaitPid( const std::string &text, unsigned long long &pid ) {
	if ( text.empty() ) {
		return false;
	}
	for ( const char c : text ) {
		if ( c < '0' || c > '9' ) {
			return false;
		}
	}
	errno = 0;
	char *end = nullptr;
	const unsigned long long parsed = std::strtoull( text.c_str(), &end, 10 );
	if ( errno == ERANGE || end != text.c_str() + text.size() ) {
		return false;
	}
#if defined( _WIN32 )
	if ( parsed > static_cast<unsigned long long>( ( std::numeric_limits<DWORD>::max )() ) ) {
		return false;
	}
#else
	if ( parsed > static_cast<unsigned long long>( ( std::numeric_limits<pid_t>::max )() ) ) {
		return false;
	}
#endif
	pid = parsed;
	return true;
}

// Waits for the game to exit. True once it has (or was never running).
bool WaitForProcess( unsigned long long pid ) {
	if ( pid == 0 ) {
		return true;
	}
#if defined( _WIN32 )
	HANDLE process = OpenProcess( SYNCHRONIZE, FALSE, static_cast<DWORD>( pid ) );
	if ( process == nullptr ) {
		return GetLastError() == ERROR_INVALID_PARAMETER;	// already gone; fail on access-denied
	}
	const DWORD waited = WaitForSingleObject( process, WAIT_FOR_GAME_SECONDS * 1000 );
	CloseHandle( process );
	return waited == WAIT_OBJECT_0;
#else
	const pid_t targetPid = static_cast<pid_t>( pid );
	if ( targetPid <= 0 ) {
		return false;
	}
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( WAIT_FOR_GAME_SECONDS );
	while ( std::chrono::steady_clock::now() < deadline ) {
		if ( kill( targetPid, 0 ) != 0 ) {
			if ( errno == ESRCH ) {
				return true;
			}
			if ( errno == EPERM ) {
				return false;
			}
		}
		std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
	}
	return false;
#endif
}

// Antivirus scanners and indexers can hold a file just written for a moment,
// so a refused move is retried for a while before it counts as a failure.
bool MoveWithRetry( const fs::path &from, const fs::path &to, std::string &error ) {
	std::error_code ec;
	fs::create_directories( to.parent_path(), ec );
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds( MOVE_RETRY_MILLISECONDS );
	for ( ;; ) {
		fs::rename( from, to, ec );
		if ( !ec ) {
			return true;
		}
		if ( std::chrono::steady_clock::now() >= deadline ) {
			error = "cannot move " + ToUtf8( from ) + " to " + ToUtf8( to ) + ": " + ec.message();
			return false;
		}
		std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
	}
}

struct Step {
	std::string	relative;
	bool		backedUp = false;	// the previous file now sits in backup/
	bool		installed = false;	// the staged file now sits in the install
};

void Undo( std::vector<Step> &steps, const fs::path &install, const fs::path &stage, const fs::path &backup ) {
	for ( auto step = steps.rbegin(); step != steps.rend(); ++step ) {
		const fs::path relative = FromUtf8( step->relative );
		std::string error;
		if ( step->installed && !MoveWithRetry( install / relative, stage / relative, error ) ) {
			logFile.Line( "rollback: " + error );
		}
		if ( step->backedUp && !MoveWithRetry( backup / relative, install / relative, error ) ) {
			logFile.Line( "rollback: " + error );
		}
	}
	steps.clear();
}

bool VerifyNoSymlinkComponents( const fs::path &root, const fs::path &relative, std::string &error ) {
	fs::path probe = root;
	for ( const fs::path &part : relative ) {
		probe /= part;
		std::error_code ec;
		const fs::file_status st = fs::symlink_status( probe, ec );
		if ( ec ) {
			if ( ec == std::errc::no_such_file_or_directory ) {
				return true;
			}
			error = "cannot inspect " + ToUtf8( probe ) + ": " + ec.message();
			return false;
		}
		if ( fs::is_symlink( st ) ) {
			error = "refusing to traverse link: " + ToUtf8( probe );
			return false;
		}
	}
	return true;
}

bool Apply( const UpdatePlan &plan, const fs::path &updateDir, std::string &error ) {
	const fs::path install = updateDir.parent_path();
	const fs::path stage = updateDir / STAGE_DIRECTORY;
	const fs::path backup = updateDir / BACKUP_DIRECTORY;
	std::error_code ec;

	std::unordered_set<std::string> seenPaths;
	for ( const std::string &file : plan.files ) {
		if ( !IsSafeRelativePath( file ) || !seenPaths.insert( AsciiLowercase( file ) ).second ) {
			error = "invalid or duplicate plan entry: " + file;
			return false;
		}
		const fs::path relative = FromUtf8( file );
		if ( !VerifyNoSymlinkComponents( stage, relative, error ) || !VerifyNoSymlinkComponents( install, relative, error ) ) {
			return false;
		}
		const fs::file_status stagedStatus = fs::symlink_status( stage / relative, ec );
		if ( ec || !fs::is_regular_file( stagedStatus ) ) {
			error = "staged file is missing: " + file;
			return false;
		}
	}
	for ( const std::string &file : plan.removals ) {
		if ( !IsSafeRelativePath( file ) || !seenPaths.insert( AsciiLowercase( file ) ).second ) {
			error = "invalid or overlapping removal entry: " + file;
			return false;
		}
		const fs::path relative = FromUtf8( file );
		if ( !VerifyNoSymlinkComponents( install, relative, error ) ) {
			return false;
		}
	}

	const fs::file_status backupStatus = fs::symlink_status( backup, ec );
	if ( !ec && fs::is_symlink( backupStatus ) ) {
		error = "refusing to clear linked backup folder";
		return false;
	}
	fs::remove_all( backup, ec );

	std::vector<Step> steps;
	steps.reserve( plan.files.size() + plan.removals.size() );
	for ( const std::string &file : plan.files ) {
		const fs::path relative = FromUtf8( file );
		Step step;
		step.relative = file;
		ec.clear();
		const fs::file_status existing = fs::symlink_status( install / relative, ec );
		if ( ec && ec != std::errc::no_such_file_or_directory ) {
			error = "cannot inspect " + file + ": " + ec.message();
			Undo( steps, install, stage, backup );
			return false;
		}
		if ( !ec && fs::exists( existing ) ) {
			if ( fs::is_symlink( existing ) ) {
				error = "a link is in the way of " + file;
				Undo( steps, install, stage, backup );
				return false;
			}
			if ( fs::is_directory( existing ) ) {
				error = "a folder is in the way of " + file;
				Undo( steps, install, stage, backup );
				return false;
			}
			if ( !MoveWithRetry( install / relative, backup / relative, error ) ) {
				Undo( steps, install, stage, backup );
				return false;
			}
			step.backedUp = true;
		}
		if ( !MoveWithRetry( stage / relative, install / relative, error ) ) {
			steps.push_back( step );
			Undo( steps, install, stage, backup );
			return false;
		}
		step.installed = true;
		steps.push_back( step );
	}
	for ( const std::string &file : plan.removals ) {
		const fs::path relative = FromUtf8( file );
		ec.clear();
		const fs::file_status existing = fs::symlink_status( install / relative, ec );
		if ( ec ) {
			if ( ec == std::errc::no_such_file_or_directory ) {
				continue;
			}
			error = "cannot inspect " + file + ": " + ec.message();
			Undo( steps, install, stage, backup );
			return false;
		}
		if ( !fs::is_regular_file( existing ) ) {
			continue;
		}
		Step step;
		step.relative = file;
		if ( !MoveWithRetry( install / relative, backup / relative, error ) ) {
			Undo( steps, install, stage, backup );
			return false;
		}
		step.backedUp = true;
		steps.push_back( step );
	}
	logFile.Line( "moved " + std::to_string( plan.files.size() ) + " files in, retired " + std::to_string( plan.removals.size() ) );
	return true;
}

#if defined( _WIN32 )
std::wstring Widen( const std::string &text ) {
	if ( text.empty() || text.size() > static_cast<std::size_t>( ( std::numeric_limits<int>::max )() ) ) {
		return std::wstring();
	}
	const int length = MultiByteToWideChar( CP_UTF8, 0, text.data(), static_cast<int>( text.size() ), nullptr, 0 );
	if ( length <= 0 ) {
		return std::wstring();
	}
	std::wstring wide( static_cast<std::size_t>( length ), L'\0' );
	if ( MultiByteToWideChar( CP_UTF8, 0, text.data(), static_cast<int>( text.size() ), wide.data(), length ) <= 0 ) {
		return std::wstring();
	}
	return wide;
}
#endif

bool Relaunch( const UpdatePlan &plan, const fs::path &executable, std::string &error ) {
	const std::string executableUtf8 = ToUtf8( executable );
#if defined( _WIN32 )
	std::wstring commandLine = L"\"" + executable.wstring() + L"\"";
	if ( !plan.commandTail.empty() ) {
		commandLine += L" " + Widen( plan.commandTail );
	}
	const std::wstring workingDir = plan.workingDir.empty() ? executable.parent_path().wstring() : FromUtf8( plan.workingDir ).wstring();
	STARTUPINFOW startup {};
	startup.cb = sizeof( startup );
	PROCESS_INFORMATION process {};
	if ( !CreateProcessW( executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
			workingDir.c_str(), &startup, &process ) ) {
		error = "cannot start " + executableUtf8 + " (error " + std::to_string( GetLastError() ) + ")";
		return false;
	}
	CloseHandle( process.hThread );
	CloseHandle( process.hProcess );
	return true;
#else
	std::vector<std::string> arguments;
	arguments.push_back( executableUtf8 );
	arguments.insert( arguments.end(), plan.arguments.begin(), plan.arguments.end() );
	std::vector<char *> argv;
	for ( std::string &argument : arguments ) {
		argv.push_back( argument.data() );
	}
	argv.push_back( nullptr );
	const pid_t child = fork();
	if ( child < 0 ) {
		error = "cannot start " + executableUtf8 + ": fork failed";
		return false;
	}
	if ( child == 0 ) {
		long maxFd = sysconf( _SC_OPEN_MAX );
		if ( maxFd < 3 || maxFd > 65536 ) {
			maxFd = 4096;
		}
		for ( int fd = 3; fd < static_cast<int>( maxFd ); ++fd ) {
			close( fd );
		}
		const std::string workingDir = plan.workingDir.empty() ? ToUtf8( executable.parent_path() ) : plan.workingDir;
		if ( chdir( workingDir.c_str() ) != 0 && chdir( ToUtf8( executable.parent_path() ).c_str() ) != 0 ) {
			// Start from wherever we are; the game finds its files from its own path.
		}
		setsid();
		execv( executableUtf8.c_str(), argv.data() );
		_exit( 127 );
	}
	return true;
#endif
}

void TellPlayer( const std::string &message ) {
	if ( message.empty() ) {
		return;
	}
#if defined( _WIN32 )
	MessageBoxW( nullptr, Widen( message ).c_str(), L"openQ4", MB_OK | MB_ICONWARNING );
#else
	std::fprintf( stderr, "%s\n", message.c_str() );
#endif
}

int Run( const std::vector<std::string> &arguments ) {
	fs::path updateDir;
	unsigned long long pid = 0;
	for ( std::size_t i = 1; i < arguments.size(); ++i ) {
		if ( arguments[ i ] == "--apply" && i + 1 < arguments.size() ) {
			updateDir = FromUtf8( arguments[ ++i ] );
		} else if ( arguments[ i ] == "--wait-pid" && i + 1 < arguments.size() ) {
			if ( !ParseWaitPid( arguments[ ++i ], pid ) ) {
				std::fprintf( stderr, "openQ4-updater: invalid --wait-pid value\n" );
				return 2;
			}
		}
	}
	if ( updateDir.empty() ) {
		std::fprintf( stderr, "usage: openQ4-updater --apply <install>/.update [--wait-pid <pid>]\n" );
		return 2;
	}
	std::error_code ec;
	updateDir = fs::weakly_canonical( fs::absolute( updateDir, ec ), ec );
	if ( updateDir.filename() != UPDATE_DIRECTORY || !fs::is_directory( updateDir, ec ) ) {
		std::fprintf( stderr, "openQ4-updater: %s is not an openQ4 update folder\n", ToUtf8( updateDir ).c_str() );
		return 2;
	}
	logFile.Open( updateDir / HELPER_LOG_FILE );
	logFile.Line( "openQ4-updater started for " + ToUtf8( updateDir ) );

	UpdatePlan plan;
	UpdateResult result;
	std::string planText;
	std::string error;
	if ( !ReadText( updateDir / PLAN_FILE, planText ) || !ParsePlan( planText, plan, error ) ) {
		logFile.Line( "no usable plan: " + error );
		return 1;
	}
	result.version = plan.version;
	result.fromVersion = plan.fromVersion;

	const fs::path install = updateDir.parent_path();
	std::error_code installEc;
	std::error_code relaunchEc;
	const fs::path planInstall = fs::weakly_canonical( FromUtf8( plan.installDir ), installEc );
	const fs::path relaunch = fs::weakly_canonical( FromUtf8( plan.relaunch ), relaunchEc );
	bool pathRejected = false;
	if ( installEc || relaunchEc || planInstall.empty() || relaunch.empty() ||
		 planInstall != install || relaunch.parent_path() != install ) {
		error = "the plan names a different install folder";
		pathRejected = true;
	} else if ( !WaitForProcess( pid ) ) {
		error = "openQ4 did not close within " + std::to_string( WAIT_FOR_GAME_SECONDS ) + " seconds";
	} else {
		logFile.Line( "game closed; installing " + plan.version );
		result.succeeded = Apply( plan, updateDir, error );
	}
	result.detail = result.succeeded ? "installed" : error;
	logFile.Line( result.succeeded ? "installed " + plan.version : "failed: " + error );
	if ( !WriteText( updateDir / RESULT_FILE, FormatResult( result ) ) ) {
		logFile.Line( "cannot write the result file" );
	}
	// The plan is spent either way; a later start must not apply it again.
	fs::remove( updateDir / PLAN_FILE, ec );

	if ( pathRejected ) {
		return 1;	// never launch an executable path that failed install-folder validation
	}
	if ( error.rfind( "openQ4 did not close", 0 ) == 0 ) {
		return 1;	// the game is still running; starting another copy would only confuse
	}
	std::error_code finalRelaunchEc;
	const fs::path finalRelaunch = fs::weakly_canonical( FromUtf8( plan.relaunch ), finalRelaunchEc );
	const fs::file_status relaunchStatus = fs::symlink_status( finalRelaunch, finalRelaunchEc );
	if ( finalRelaunchEc || finalRelaunch.empty() || finalRelaunch.parent_path() != install || !fs::is_regular_file( relaunchStatus ) ) {
		logFile.Line( "refusing to launch invalid executable path after apply" );
		logFile.Close();
		TellPlayer( plan.restartFailedMessage );
		return 1;
	}
	std::string launchError;
	if ( !Relaunch( plan, finalRelaunch, launchError ) ) {
		logFile.Line( launchError );
		logFile.Close();
		TellPlayer( plan.restartFailedMessage );
		return 1;
	}
	logFile.Line( "started " + plan.relaunch );
	logFile.Close();
	return result.succeeded ? 0 : 1;
}

} // namespace

#if defined( _WIN32 )
int WINAPI wWinMain( HINSTANCE, HINSTANCE, PWSTR, int ) {
	int count = 0;
	LPWSTR *wide = CommandLineToArgvW( GetCommandLineW(), &count );
	std::vector<std::string> arguments;
	for ( int i = 0; wide != nullptr && i < count; ++i ) {
		arguments.push_back( ToUtf8( fs::path( wide[ i ] ) ) );
	}
	if ( wide != nullptr ) {
		LocalFree( wide );
	}
	return Run( arguments );
}
#else
int main( int argc, char **argv ) {
	std::vector<std::string> arguments( argv, argv + argc );
	return Run( arguments );
}
#endif
