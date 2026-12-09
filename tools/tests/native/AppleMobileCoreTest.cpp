// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
// Native contract tests for Apple mobile shell policy core (AppleMobileCore.h).

#include "src/sys/macos/AppleMobileCore.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check( bool cond, const char *msg ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", msg );
		++g_failures;
	}
}

std::vector<std::string> MakeOfficialPaks( int from, int to ) {
	std::vector<std::string> files;
	for ( int i = from; i <= to; ++i ) {
		char buf[16];
		std::snprintf( buf, sizeof( buf ), "pak%03d.pk4", i );
		files.emplace_back( buf );
	}
	return files;
}

void TestJetsamBudget() {
	using namespace openq4::apple;
	Check( ComputeJetsamBudgetMB( 0 ) == 512, "zero available memory falls back to 512 MB" );
	Check( ComputeJetsamBudgetMB( 3ULL * 1024ULL * 1024ULL * 1024ULL ) == 1024, "3 GiB available -> 1024 MB budget" );
	Check( ComputeJetsamBudgetMB( 6ULL * 1024ULL * 1024ULL * 1024ULL ) == 2048, "6 GiB available -> 2048 MB budget" );
	Check( ComputeJetsamBudgetMB( 1024ULL ) == 1, "tiny non-zero memory clamps to 1 MB floor" );
}

void TestMvkEnvAllowlist() {
	using namespace openq4::apple;
	Check( IsAllowedMvkEnvKey( "MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS" ), "MVK_CONFIG_* allowed" );
	Check( IsAllowedMvkEnvKey( "ALSOFT_LOGLEVEL" ), "ALSOFT_* allowed" );
	Check( !IsAllowedMvkEnvKey( "MVK_CONFIG_" ), "empty MVK_CONFIG_ suffix rejected" );
	Check( !IsAllowedMvkEnvKey( "DYLD_INSERT_LIBRARIES" ), "DYLD_* rejected" );
	Check( !IsAllowedMvkEnvKey( "PATH" ), "PATH rejected" );
	Check( !IsAllowedMvkEnvKey( "MVK_CONFIG_FOO;rm" ), "non-alnum env key rejected" );
}

void TestRetailAssetClassifier() {
	using namespace openq4::apple;

	{
		const auto r = ClassifyRetailQ4BaseFiles( {} );
		Check( r.state == RetailAssetState::Empty, "empty dir -> Empty" );
	}
	{
		auto files = MakeOfficialPaks( 1, 12 );
		files.emplace_back( "zpak_english.pk4" );
		const auto r = ClassifyRetailQ4BaseFiles( files );
		Check( r.state == RetailAssetState::Unpatched10, "pak001..012 without 013..022 -> Unpatched10" );
		Check( r.foundOfficialPaks == 12 && r.hasLanguageZpak, "Unpatched10 counts 12 paks + zpak" );
	}
	{
		auto files = MakeOfficialPaks( 1, 21 );
		const auto r = ClassifyRetailQ4BaseFiles( files );
		Check( r.state == RetailAssetState::Incomplete, "missing pak022 -> Incomplete" );
		Check( r.missingPaks.size() == 1 && r.missingPaks[0] == "pak022.pk4", "reports pak022.pk4 missing" );
	}
	{
		auto files = MakeOfficialPaks( 1, 22 );
		files.emplace_back( "PAK001.PK4" );
		const auto r = ClassifyRetailQ4BaseFiles( files );
		Check( r.state == RetailAssetState::CaseCollision, "pak001.pk4 + PAK001.PK4 -> CaseCollision" );
		Check( r.collidingNames.size() == 1 && r.collidingNames[0] == "pak001.pk4", "records colliding lowercase name" );
	}
	{
		auto files = MakeOfficialPaks( 1, 22 );
		files.emplace_back( "ZPAK_ENGLISH.PK4" );
		const auto r = ClassifyRetailQ4BaseFiles( files );
		Check( r.state == RetailAssetState::Ready, "22 official paks + zpak -> Ready" );
		Check( r.foundOfficialPaks == 22 && r.hasLanguageZpak && r.missingPaks.empty(), "Ready report fields match" );
	}
}

void TestDataOnlyModValidation() {
	using namespace openq4::apple;

	Check( ValidateDataOnlyModDirectory( "q4base", { "mod.pk4" } ) == ModValidationResult::ReservedName, "q4base reserved" );
	Check( ValidateDataOnlyModDirectory( "baseoq4", { "mod.pk4" } ) == ModValidationResult::ReservedName, "baseoq4 reserved" );
	Check( ValidateDataOnlyModDirectory( "q4xbase", { "mod.pk4" } ) == ModValidationResult::ReservedName, "q4xbase reserved" );
	Check( ValidateDataOnlyModDirectory( "../escape", { "mod.pk4" } ) == ModValidationResult::InvalidName, "traversal rejected" );
	Check( ValidateDataOnlyModDirectory( "q4max", { "pak0.pk4", "gamex86.dll" } ) == ModValidationResult::ContainsNativeCode, "DLL mod rejected" );
	Check( ValidateDataOnlyModDirectory( "q4max", { "pak0.pk4", "game_arm64.dylib" } ) == ModValidationResult::ContainsNativeCode, "dylib mod rejected" );
	Check( ValidateDataOnlyModDirectory( "empty_mod", { "readme.txt" } ) == ModValidationResult::NoPakFiles, "no pk4 rejected" );
	Check( ValidateDataOnlyModDirectory( "hd_textures", { "textures.pk4", "readme.txt" } ) == ModValidationResult::Valid, "data-only PK4 mod valid" );
}

void TestDeepLinkParser() {
	using namespace openq4::apple;

	{
		const auto a = ParseDeepLinkURL( "openq4://" );
		Check( a.kind == DeepLinkKind::OpenApp, "openq4:// -> OpenApp" );
	}
	{
		const auto a = ParseDeepLinkURL( "OPENQ4://continue/" );
		Check( a.kind == DeepLinkKind::ContinueGame, "openq4://continue -> ContinueGame" );
	}
	{
		const auto a = ParseDeepLinkURL( "openq4://map/game/airdefense1" );
		Check( a.kind == DeepLinkKind::LoadMap && a.argument == "game/airdefense1", "valid SP map accepted" );
	}
	{
		const auto a = ParseDeepLinkURL( "openq4://map/mp/q4dm1" );
		Check( a.kind == DeepLinkKind::LoadMap && a.argument == "mp/q4dm1", "valid MP map accepted" );
	}
	{
		const auto a = ParseDeepLinkURL( "openq4://connect/quake.example.com:28004" );
		Check( a.kind == DeepLinkKind::ConnectServer && a.argument == "quake.example.com:28004", "host:port accepted" );
	}
	{
		const auto a = ParseDeepLinkURL( "openq4://connect/[2001:db8::1]:28004" );
		Check( a.kind == DeepLinkKind::ConnectServer && a.argument == "[2001:db8::1]:28004", "IPv6:port accepted" );
	}
	{
		const auto a = ParseDeepLinkURL( "openq4://mod/hd_textures" );
		Check( a.kind == DeepLinkKind::SelectMod && a.argument == "hd_textures", "valid mod accepted" );
	}

	// Command injection, path traversal, bad ports, forbidden schemes must all fail closed.
	const char *rejected[] = {
		"https://example.com",
		"openq4://console/quit",
		"openq4://map/game/airdefense1;quit",
		"openq4://map/game/airdefense1%0aquit",
		"openq4://map/../secret",
		"openq4://connect/host:99999",
		"openq4://connect/host:0",
		"openq4://connect/host;exec",
		"openq4://mod/q4base",
		"openq4://mod/a/b",
		"openq4://continue/extra",
	};
	for ( const char *bad : rejected ) {
		const auto a = ParseDeepLinkURL( bad );
		Check( a.kind == DeepLinkKind::Invalid, bad );
	}
}

} // namespace

int main() {
	TestJetsamBudget();
	TestMvkEnvAllowlist();
	TestRetailAssetClassifier();
	TestDataOnlyModValidation();
	TestDeepLinkParser();
	if ( g_failures != 0 ) {
		std::fprintf( stderr, "AppleMobileCoreTest FAILED (%d failure(s))\n", g_failures );
		return EXIT_FAILURE;
	}
	std::printf( "AppleMobileCoreTest PASS\n" );
	return EXIT_SUCCESS;
}
