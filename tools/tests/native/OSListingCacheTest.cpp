// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
// Case-recovery directory listings (OSListingCache.h) against a fake disk.
#include "../../../src/framework/OSListingCache.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <thread>

using openq4::OSListingCache;

namespace {

int checks = 0;
void Check( bool condition, const char *message ) {
	if ( !condition ) {
		std::fprintf( stderr, "OSListingCacheTest: %s\n", message );
		std::exit( 1 );
	}
	checks++;
}

struct Disk {
	std::map<std::string, std::vector<std::string>> files, directories;
	std::atomic<int> listings { 0 };
};

bool List( const char *directory, bool directoriesOnly, std::vector<std::string> &names, void *context ) {
	Disk &disk = *static_cast<Disk *>( context );
	disk.listings++;
	const auto &table = directoriesOnly ? disk.directories : disk.files;
	const auto found = table.find( directory );
	if ( found == table.end() ) {
		return false;
	}
	names = found->second;
	return true;
}

}

int main() {
	Disk disk;
	disk.files["/q4/baseoq4/textures"] = { "Wall.TGA", "wall.tga", "Floor.tga" };
	disk.directories["/q4/baseoq4"] = { "Textures", "guis" };
	OSListingCache cache;
	std::string resolved;

	Check( cache.Find( "/q4/baseoq4/textures", "wall.tga", false, true, List, &disk, resolved ) && resolved == "wall.tga",
		"the exact spelling wins over another letter case" );
	Check( cache.Find( "/q4/baseoq4/textures", "FLOOR.TGA", false, true, List, &disk, resolved ) && resolved == "Floor.tga",
		"another letter case resolves to the name on disk" );
	Check( cache.Find( "/q4/baseoq4/textures", "WALL.tga", false, true, List, &disk, resolved ) && resolved == "Wall.TGA",
		"of two folded matches the first listed wins, as the uncached walk chose" );
	Check( !cache.Find( "/q4/baseoq4/textures", "ceiling.tga", false, true, List, &disk, resolved ), "a missing name is missing" );
	Check( disk.listings == 1 && cache.Hits() == 3, "a cacheable directory is listed once for every lookup in it" );
	Check( cache.Find( "/q4/baseoq4/textures/", "floor.tga", false, true, List, &disk, resolved ) && disk.listings == 1,
		"a trailing separator names the same directory" );
	Check( cache.Find( "\\q4\\baseoq4\\textures", "floor.tga", false, true, List, &disk, resolved ) && disk.listings == 1,
		"so does the other separator style" );

	Check( cache.Find( "/q4/baseoq4", "textures", true, true, List, &disk, resolved ) && resolved == "Textures" && disk.listings == 2,
		"directories and files are listed and kept apart" );
	Check( !cache.Find( "/q4/baseoq4", "wall.tga", true, true, List, &disk, resolved ), "a file is not found as a directory" );

	Check( !cache.Find( "/q4/missing", "x", false, true, List, &disk, resolved ) && disk.listings == 3, "a missing directory is listed" );
	Check( !cache.Find( "/q4/missing", "y", false, true, List, &disk, resolved ) && disk.listings == 3, "and remembered as missing" );

	disk.files["/home/save/generated"] = { "a.bimage" };
	Check( cache.Find( "/home/save/generated", "A.bimage", false, false, List, &disk, resolved ) && disk.listings == 4, "uncached lookups list" );
	disk.files["/home/save/generated"].push_back( "b.bimage" );
	Check( cache.Find( "/home/save/generated", "b.bimage", false, false, List, &disk, resolved ) && disk.listings == 5,
		"and list again, so a file written since is found" );

	disk.files["/q4/baseoq4/textures"].push_back( "Ceiling.tga" );
	cache.Forget( "/q4/baseoq4/textures" );
	Check( cache.Find( "/q4/baseoq4/textures", "ceiling.tga", false, true, List, &disk, resolved ) && resolved == "Ceiling.tga" && disk.listings == 6,
		"a forgotten directory is listed afresh" );
	Check( cache.Find( "/q4/baseoq4", "guis", true, true, List, &disk, resolved ) && disk.listings == 6,
		"forgetting a directory keeps its parent's listing" );
	cache.Forget( "/q4/baseoq4" );
	Check( cache.Find( "/q4/baseoq4", "guis", true, true, List, &disk, resolved ) && disk.listings == 7,
		"Forget drops a directory's subdirectory listing as well as its files" );
	disk.files["/q4/missing"] = { "x" };
	cache.Clear();
	Check( cache.Size() == 0, "Clear empties the cache" );
	Check( cache.Find( "/q4/missing", "x", false, true, List, &disk, resolved ) && disk.listings == 8,
		"a directory created since is found after a clear" );

	Check( OSListingCache::IsUnder( "/Home/Save/baseoq4/generated", "/home/save" ), "under the save path, whatever the case" );
	Check( OSListingCache::IsUnder( "C:\\Q4\\home", "c:/q4/home/" ), "a root's own directory counts, in either separator style" );
	Check( !OSListingCache::IsUnder( "/home/saved/baseoq4", "/home/save" ), "a sibling that shares a prefix does not" );
	Check( !OSListingCache::IsUnder( "/q4/baseoq4", "" ), "an empty root contains nothing" );

	// Lookups from loading threads while the main thread clears and forgets.
	{
		Disk shared;
		for ( int d = 0; d < 16; d++ ) {
			std::vector<std::string> names;
			for ( int f = 0; f < 32; f++ ) {
				names.push_back( "File" + std::to_string( f ) + ".tga" );
			}
			shared.files["/q4/d" + std::to_string( d )] = names;
		}
		OSListingCache racing;
		std::atomic<bool> wrong { false };
		std::vector<std::thread> threads;
		for ( int t = 0; t < 4; t++ ) {
			threads.emplace_back( [&, t]() {
				std::string out;
				for ( int i = 0; i < 4000; i++ ) {
					const std::string dir = "/q4/d" + std::to_string( ( i + t ) % 16 );
					const std::string name = "file" + std::to_string( i % 32 ) + ".TGA";
					if ( !racing.Find( dir.c_str(), name.c_str(), false, true, List, &shared, out )
							|| out != "File" + std::to_string( i % 32 ) + ".tga" ) {
						wrong = true;
					}
				}
			} );
		}
		for ( int i = 0; i < 400; i++ ) {
			if ( i % 2 ) {
				racing.Clear();
			} else {
				racing.Forget( ( "/q4/d" + std::to_string( i % 16 ) ).c_str() );
			}
		}
		for ( std::thread &thread : threads ) {
			thread.join();
		}
		Check( !wrong, "every concurrent lookup resolves, while the cache is cleared under it" );
		Check( racing.Hits() > 0, "and the cache still serves most of them" );
	}

	std::printf( "OSListingCacheTest: %d checks passed\n", checks );
	return 0;
}
