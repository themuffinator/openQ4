#!/usr/bin/env python3
"""Regression checks for case-sensitive filesystem path segment handling."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def read_companion(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def require(haystack: str, needle: str, context: str) -> None:
    if needle not in haystack:
        raise AssertionError(f"Missing {needle!r} in {context}")


def reject(haystack: str, needle: str, context: str) -> None:
    if needle in haystack:
        raise AssertionError(f"Unexpected {needle!r} in {context}")


def require_exact_child(parent_relative_path: str, child_name: str, context: str) -> None:
    parent = ROOT / parent_relative_path
    names = {child.name for child in parent.iterdir()}
    if child_name not in names:
        raise AssertionError(f"Missing exact-case child {child_name!r} in {context}")


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start == -1:
        raise AssertionError(f"Missing function signature {signature!r}")

    depth = 0
    for index in range(start, len(source)):
        char = source[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start : index + 1]

    raise AssertionError(f"Could not find end of function {signature!r}")


def require_order(haystack: str, first: str, second: str, context: str) -> None:
    first_index = haystack.find(first)
    second_index = haystack.find(second)
    if first_index == -1 or second_index == -1:
        raise AssertionError(f"Missing ordered symbols {first!r} and/or {second!r} in {context}")
    if first_index >= second_index:
        raise AssertionError(f"Expected {first!r} before {second!r} in {context}")


def validate_filesystem_case_resolution() -> None:
    source = read("src/framework/FileSystem.cpp")
    resolver = function_body(source, "bool idFileSystemLocal::ResolveCaseInsensitiveOSPath(")
    finder = function_body(source, "bool idFileSystemLocal::FindCaseInsensitiveOSPathEntry(")
    open_os_file = function_body(source, "FILE *idFileSystemLocal::OpenOSFile(")
    build_os_path = function_body(source, "const char *idFileSystemLocal::BuildOSPath(")
    list_os_files = function_body(source, "int\tidFileSystemLocal::ListOSFiles(")

    reject(source, "IMPORTANT: This only applies to files, and not to directories", "filesystem case sensitivity notes")
    reject(source, "forcing the path to lowercase", "filesystem case sensitivity notes")
    reject(build_os_path, "testPath.ToLower();", "BuildOSPath case-sensitive directory handling")
    reject(build_os_path, "Fixed up to %s", "BuildOSPath lowercase fallback")

    require(source, "FindCaseInsensitiveOSPathEntry", "filesystem case segment declarations")
    require(source, "ResolveCaseInsensitiveOSPath", "filesystem case segment declarations")

    # The finder takes its listings from OSListingCache.h (exact spelling
    # first, then any letter case; tools/tests/native/OSListingCacheTest.cpp),
    # which keeps them only outside the writable roots.
    require(finder, "osListingCache.Find( listDirectory, segment, directoryOnly, OSListingCacheable( listDirectory ),",
            "case-insensitive segment finder")
    lister = function_body(source, "static bool FS_ListOSDirectory(")
    require(lister, 'Sys_ListFiles( directory, directoriesOnly ? "/" : "", entries )', "case-recovery directory lister")
    cacheable = function_body(source, "bool idFileSystemLocal::OSListingCacheable(")
    for root in ("fs_savepath.GetString()", "fs_cachepath.GetString()", "fs_homepath.GetString()",
                 'cvarSystem->GetCVarString( "fs_devpath" )'):
        require(cacheable, root, "writable roots are listed afresh")
    cache = read("src/framework/OSListingCache.h")
    require(cache, "const auto exact = listing->exact.find( name );", "exact spelling preferred")
    require_order(cache, "listing->exact.find( name )", "listing->folded.find( Fold( name ) )", "exact spelling before letter case")
    require(cache, "std::lock_guard<std::mutex> lock( mutex );", "listings shared with the loading threads")
    require(open_os_file, "ForgetOSListingFor( fileName );", "a write drops its directory's listing")
    require(open_os_file, "FindCaseInsensitiveOSPathEntry( fpath.c_str(), wantedName.c_str(), false, resolvedEntry )",
            "OpenOSFile's last fallback uses the guarded listings")
    reject(open_os_file, "ListOSFiles(", "OpenOSFile's last fallback uses the guarded listings")
    create = function_body(source, "void idFileSystemLocal::CreateOSPath(")
    require(create, "osListingCache.Clear();", "a created directory clears the kept listings")
    clear_dir_cache = function_body(source, "void idFileSystemLocal::ClearDirCache(")
    reject(clear_dir_cache, "osListingCache", "every OpenFileWrite clears dir_cache; the listings must survive it")

    require(resolver, "resolvedPath.AppendPath( resolvedSegment );", "case-insensitive path resolver")
    require(resolver, "const bool exactEntryMatches = stat( exactPath.c_str(), &exactStat ) == 0", "exact-case path fast path")
    require(resolver, "directoryOnly ? S_ISDIR( exactStat.st_mode ) : !S_ISDIR( exactStat.st_mode )", "exact-case entry type check")
    require(resolver, "#ifndef WIN32", "POSIX-only exact-case stat fast path")
    require(resolver, "const bool exactEntryMatches = false;", "Windows case-recovery enumeration fallback")
    require_order(resolver, "#ifndef WIN32", "struct stat exactStat;", "POSIX stat declaration guard")
    require_order(resolver, "struct stat exactStat;", "#else", "POSIX stat declaration guard")
    require_order(resolver, "#else", "const bool exactEntryMatches = false;", "Windows case-recovery enumeration fallback")
    require_order(resolver, "const bool exactEntryMatches = false;", "#endif", "Windows compile-safe stat guard")
    require(resolver, "if ( exactEntryMatches )", "exact-case path fast path")
    require_order(resolver, "if ( exactEntryMatches )", "FindCaseInsensitiveOSPathEntry", "exact lookup before directory enumeration")
    require(resolver, "could not resolve %s segment", "case-insensitive path resolver diagnostics")
    require(resolver, "directoryOnly ? \"directory\" : \"file\"", "case-insensitive path resolver diagnostics")
    require(resolver, "ReplaceSeparators( resolvedPath );", "case-insensitive path resolver separator normalization")

    require(open_os_file, "ResolveCaseInsensitiveOSPath( fileName, resolvedFileName, true, &resolvedExists )", "OpenOSFile file case recovery")
    require(open_os_file, "fopen( resolvedFileName, mode )", "OpenOSFile resolved path open")
    require(open_os_file, "ResolveCaseInsensitiveOSPath( fpath.c_str(), resolvedPath, false )", "OpenOSFile directory case recovery")
    # The directory fallback repeats the resolver's own lookups, so it only runs
    # when the resolver found the path in some letter case but could not open it.
    require_order(open_os_file, "ResolveCaseInsensitiveOSPath( fileName, resolvedFileName, true, &resolvedExists )",
                  "if ( !resolvedExists ) {", "OpenOSFile skips the fallback for a path missing in every case")
    require_order(open_os_file, "if ( !resolvedExists ) {", "ResolveCaseInsensitiveOSPath( fpath.c_str(), resolvedPath, false )",
                  "OpenOSFile skips the fallback for a path missing in every case")
    # The resolver reports existence only once every segment resolved.
    require_order(resolver, "*outExists = false;", "while ( index < pathLength ) {", "case-insensitive path resolver existence report")
    if resolver.rfind("*outExists = true;") < resolver.rfind("resolvedPath.AppendPath( resolvedSegment );"):
        raise AssertionError("ResolveCaseInsensitiveOSPath must report existence only after every segment resolved")
    if resolver.count("*outExists = true;") != 1:
        raise AssertionError("ResolveCaseInsensitiveOSPath must report existence from one place only")

    require(build_os_path, "hasUpperDirectory", "BuildOSPath uppercase directory tracking")
    require(build_os_path, "ResolveCaseInsensitiveOSPath( directoryPath.c_str(), resolvedDirectory, false )", "BuildOSPath directory resolver")

    require(list_os_files, "ret = Sys_ListFiles( directory, extension, list );", "ListOSFiles exact lookup")
    require(list_os_files, "ResolveCaseInsensitiveOSPath( directory, resolvedDirectory, false )", "ListOSFiles case fallback")
    require(list_os_files, "ret = Sys_ListFiles( cacheDirectory, extension, list );", "ListOSFiles resolved retry")
    require_order(list_os_files, "ret = Sys_ListFiles( directory, extension, list );", "ResolveCaseInsensitiveOSPath( directory, resolvedDirectory, false )", "ListOSFiles fallback order")


def validate_posix_directory_diagnostics() -> None:
    source = read("src/sys/posix/posix_main.cpp")
    list_files = function_body(source, "int Sys_ListFiles(")

    reject(list_files, "case sensitivity of directory path can screw us up", "POSIX directory listing")
    require(list_files, 'strerror( errno )', "POSIX directory listing diagnostics")
    require(list_files, "d->d_name[1] == '\\0'", "POSIX current-directory entry rejection")
    require(list_files, "d->d_name[1] == '.' && d->d_name[2] == '\\0'", "POSIX parent-directory entry rejection")


def validate_game_relative_include_paths() -> None:
    filesystem = read("src/framework/FileSystem.cpp")
    os_to_relative = function_body(filesystem, "const char *idFileSystemLocal::OSPathToRelativePath(")
    engine_parser = read("src/idlib/Parser.cpp")
    game_parser = read_companion("src/idlib/Parser.cpp")

    require(os_to_relative, "base == OSPath || c1 == '/' || c1 == '\\\\'", "qpath-at-byte-zero recognition")
    require(os_to_relative, "c2 == '\\0' || c2 == '/' || c2 == '\\\\'", "complete game-directory segment recognition")

    for parser, context in (
        (engine_parser, "engine parser include normalization"),
        (game_parser, "GameLibs parser include normalization"),
    ):
        normalize = function_body(parser, "static void Parser_NormalizeIncludeBase(")
        require(normalize, 'GetCVarString( "fs_game" )', context)
        require(normalize, 'GetCVarString( "fs_game_base" )', context)
        require(normalize, "Parser_StripLeadingGameDirectory( basePath, OPENQ4_GAMEDIR )", context)
        require(normalize, "Parser_StripLeadingGameDirectory( basePath, BASE_MPGAMEDIR )", context)
        require(normalize, "if ( Parser_IsAbsolutePath( basePath ) )", context)
        require_order(normalize, "if ( Parser_IsAbsolutePath( basePath ) )", "OSPathToRelativePath( basePath )", context)

    require(filesystem, '"Filesystem paths: fs_basepath=', "normal-verbosity filesystem support diagnostics")
    common = read("src/framework/Common.cpp")
    require(common, '"Selected game module: logical=', "normal-verbosity game-module support diagnostics")


def validate_linux_build_path_casing() -> None:
    root_meson = read("meson.build")
    push = read(".github/workflows/push-verification.yml")
    commit = read(".github/workflows/commit-validation.yml")

    require(root_meson, 'game_libs_repo_root = meson.project_source_root()', "canonical game source path")
    reject(root_meson, "../openQ4-game", "retired companion source input")
    reject(root_meson, 'root / ".." / "OpenQ4-game"', "default GameLibs repository path")
    reject(root_meson, "../OpenQ4-game", "GameLibs repository diagnostics")

    require(root_meson, "assets/linux/openQ4-steamdeck.in", "Steam Deck launcher template input")
    require(root_meson, "assets/linux/openq4-steamdeck.desktop.in", "Steam Deck desktop template input")
    reject(root_meson, "assets/linux/OpenQ4-steamdeck.in", "Steam Deck launcher template input")
    reject(root_meson, "assets/linux/openQ4-steamdeck.desktop.in", "Steam Deck desktop template input")
    require_exact_child("assets/linux", "openQ4-steamdeck.in", "Steam Deck launcher template")
    require_exact_child("assets/linux", "openq4-steamdeck.desktop.in", "Steam Deck desktop template")

    for workflow, context in (
        (push, "push verification workflow"),
        (commit, "commit validation workflow"),
    ):
        reject(workflow, "../openQ4-game", context)
        reject(workflow, "openQ4-game.git", context)
        reject(workflow, "../OpenQ4-game", context)


def validate_release_note() -> None:
    source = read("docs/dev/release-completion.md")

    require(source, "Loose-file lookups on case-sensitive Linux and macOS filesystems now resolve existing mixed-case directory segments", "release completion notes")
    require(source, "instead of assuming lowercase paths", "release completion notes")


def validate_validation_coverage() -> None:
    validator = read("tools/validation/openq4_validate.py")
    push = read(".github/workflows/push-verification.yml")
    commit = read(".github/workflows/commit-validation.yml")

    for haystack, context in (
        (validator, "validation runner"),
        (push, "push verification workflow"),
        (commit, "commit validation workflow"),
    ):
        require(haystack, "filesystem_case_segments.py", context)


def main() -> None:
    validate_filesystem_case_resolution()
    validate_posix_directory_diagnostics()
    validate_game_relative_include_paths()
    validate_linux_build_path_casing()
    validate_release_note()
    validate_validation_coverage()
    print("filesystem_case_segments: ok")


if __name__ == "__main__":
    main()
