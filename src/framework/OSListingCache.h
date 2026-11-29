// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#ifndef OPENQ4_OS_LISTING_CACHE_H
#define OPENQ4_OS_LISTING_CACHE_H

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

/*
Directory listings for case recovery on a case-sensitive filesystem
(fs_caseSensitiveOS 1: Linux, macOS, Android, iOS). A loose-file open that
misses resolves its path segment by segment, and every segment whose spelling
differs, and every final name that is not there at all, listed its directory
afresh: a readdir plus a stat per entry. The renderer probes several candidate
paths per image and most of them are meant to miss, so a map load listed the
same directories over and over. From openQ4-ios, which found the main thread
in these listings whenever it sampled an iPhone's startup.

A listing is kept only for a directory the caller marks cacheable: the engine
writes under the save and dev paths, so those are listed afresh each time,
while install and retail data do not change during a session. The filesystem
clears the cache when it starts or restarts, when it creates a directory and
wherever it clears its own directory cache (removes and promotes), and drops a
directory's listing when it opens a file there for writing.

Lookups run on the loading threads as well as the main thread, so the map is
guarded by a mutex and a listing, once built, is shared read-only. A listing
built while the cache was cleared or a directory forgotten may predate that
change, so it answers its own lookup but is not kept.
*/
namespace openq4 {

class OSListingCache {
public:
	// Lists the names in directory: directories only, or files only. False
	// when the directory cannot be listed.
	typedef bool ( *Lister )( const char *directory, bool directoriesOnly, std::vector<std::string> &names, void *context );

	// The entry in directory spelled name in any letter case, preferring the
	// exact spelling. False when there is none.
	bool Find( const char *directory, const char *name, bool directoriesOnly, bool cacheable,
			Lister lister, void *context, std::string &resolved ) {
		if ( directory == nullptr || name == nullptr || name[0] == '\0' || lister == nullptr ) {
			return false;
		}
		const std::string key = Key( directory, directoriesOnly );
		std::shared_ptr<const Listing> listing;
		unsigned startGeneration = 0;
		if ( cacheable ) {
			std::lock_guard<std::mutex> lock( mutex );
			const auto found = listings.find( key );
			if ( found != listings.end() ) {
				listing = found->second;
			}
			startGeneration = generation;
		}
		if ( listing ) {
			hits++;
		} else {
			std::shared_ptr<Listing> built = std::make_shared<Listing>();
			std::vector<std::string> names;
			built->listed = lister( directory, directoriesOnly, names, context );
			if ( built->listed ) {
				for ( size_t i = 0; i < names.size(); i++ ) {
					built->exact.emplace( names[i], names[i] );
					built->folded.emplace( Fold( names[i] ), names[i] );	// the first spelling listed wins
				}
			}
			listingsMade++;
			listing = built;
			if ( cacheable ) {
				std::lock_guard<std::mutex> lock( mutex );
				if ( generation == startGeneration ) {
					listings.emplace( key, listing );	// a racing builder's copy stays if it was first
				}
			}
		}
		if ( !listing->listed ) {
			return false;
		}
		const auto exact = listing->exact.find( name );
		if ( exact != listing->exact.end() ) {
			resolved = exact->second;
			return true;
		}
		const auto folded = listing->folded.find( Fold( name ) );
		if ( folded != listing->folded.end() ) {
			resolved = folded->second;
			return true;
		}
		return false;
	}

	// Drops directory's listings, as a file in it is written.
	void Forget( const char *directory ) {
		if ( directory == nullptr ) {
			return;
		}
		std::lock_guard<std::mutex> lock( mutex );
		listings.erase( Key( directory, false ) );
		listings.erase( Key( directory, true ) );
		generation++;
	}

	void Clear( void ) {
		std::lock_guard<std::mutex> lock( mutex );
		listings.clear();
		generation++;
	}

	size_t Size( void ) {
		std::lock_guard<std::mutex> lock( mutex );
		return listings.size();
	}

	int ListingsMade( void ) const { return listingsMade.load(); }
	int Hits( void ) const { return hits.load(); }
	void ResetCounts( void ) {
		listingsMade = 0;
		hits = 0;
	}

	// '/' separators, no trailing one (a lone "/" stays).
	static std::string NormalizeDirectory( const char *directory ) {
		std::string path = directory != nullptr ? directory : "";
		for ( size_t i = 0; i < path.size(); i++ ) {
			if ( path[i] == '\\' ) {
				path[i] = '/';
			}
		}
		while ( path.size() > 1 && path.back() == '/' ) {
			path.pop_back();
		}
		return path;
	}

	// Whether path is root or under it, ignoring letter case and separator style.
	static bool IsUnder( const char *path, const char *root ) {
		const std::string p = Fold( NormalizeDirectory( path ) );
		const std::string r = Fold( NormalizeDirectory( root ) );
		if ( r.empty() || p.size() < r.size() || p.compare( 0, r.size(), r ) != 0 ) {
			return false;
		}
		return p.size() == r.size() || r.back() == '/' || p[ r.size() ] == '/';
	}

	static std::string Fold( const std::string &text ) {
		std::string folded = text;
		for ( size_t i = 0; i < folded.size(); i++ ) {
			if ( folded[i] >= 'A' && folded[i] <= 'Z' ) {
				folded[i] = static_cast<char>( folded[i] - 'A' + 'a' );
			}
		}
		return folded;
	}

private:
	struct Listing {
		bool listed = false;
		std::unordered_map<std::string, std::string> exact;
		std::unordered_map<std::string, std::string> folded;
	};

	static std::string Key( const char *directory, bool directoriesOnly ) {
		std::string key = NormalizeDirectory( directory );
		key += directoriesOnly ? "\n/" : "\n.";
		return key;
	}

	std::mutex mutex;
	unsigned generation = 0;
	std::unordered_map<std::string, std::shared_ptr<const Listing>> listings;
	std::atomic<int> listingsMade { 0 };
	std::atomic<int> hits { 0 };
};

} // namespace openq4

#endif
