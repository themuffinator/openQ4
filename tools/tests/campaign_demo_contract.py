#!/usr/bin/env python3
"""Structural contracts for campaign render demos (render demo v11 to v14).

A campaign recording spans every single-player level it reaches as
self-contained segments, records only gameplay frames, and ends with a raw
summary trailer. Playback loads each segment's level, keeps one timeline and
offers the level starts as markers. v12 predicts animated entities' joints
from the joints last recorded for the same handle. v13 records every drawn
gameplay frame with its own time instead of holding the game to two tics a
frame (30 Hz), and playback paces frames on those times. v14 carries the
stream in checked blocks that place themselves on the timeline, so a recording
that was cut short or damaged plays its intact blocks, a file may pass 2 GiB,
and a seek opens the file at the last level start or keyframe before its
target. These checks pin the
ordering and gating that keep a long recording decodable and its library
entry honest.
"""

from __future__ import annotations

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]
LANGUAGES = (
    "english", "german", "french", "spanish", "italian", "russian", "polish",
    "czech", "hungarian", "turkish", "ukrainian", "brazilian",
)
CAMPAIGN_STRINGS = range(41576, 41586)


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8", errors="replace")


def require(text: str, needle: str, context: str) -> None:
    if needle not in text:
        raise AssertionError(f"Missing {needle!r} in {context}")


def reject(text: str, needle: str, context: str) -> None:
    if needle in text:
        raise AssertionError(f"Unexpected {needle!r} in {context}")


def between(text: str, start: str, end: str, context: str) -> str:
    start_at = text.find(start)
    if start_at < 0:
        raise AssertionError(f"Missing start marker {start!r} in {context}")
    end_at = text.find(end, start_at + len(start))
    if end_at < 0:
        raise AssertionError(f"Missing end marker {end!r} in {context}")
    return text[start_at:end_at]


def require_order(text: str, needles: tuple[str, ...], context: str) -> None:
    position = -1
    for needle in needles:
        found = text.find(needle, position + 1)
        if found < 0:
            raise AssertionError(f"Missing {needle!r} after position {position} in {context}")
        position = found


def validate_format() -> None:
    session_h = read("src/framework/Session.h")
    require(session_h, "OPENQ4_RENDERDEMO_CURRENT_VERSION = 14;", "current render-demo version")
    require(session_h, "OPENQ4_RENDERDEMO_BLOCK_VERSION = 14;", "block-container version")
    require(session_h, "OPENQ4_RENDERDEMO_SESSION_VERSION = 11;", "session-record version")
    require(session_h, "OPENQ4_RENDERDEMO_JOINT_PREDICTION_VERSION = 12;", "joint-prediction version")
    require(session_h, "OPENQ4_RENDERDEMO_FRAME_TIME_VERSION = 13;", "frame-time version")

    demo_h = read("src/framework/DemoFile.h")
    require_order(demo_h, ("DS_FINISHED,", "DS_RENDER,", "DS_SOUND,", "DS_VERSION,", "DS_SESSION"),
                  "stable top-level demo tokens")
    require_order(demo_h, ("DSC_HEADER = 1,", "DSC_SEGMENT,", "DSC_SEGMENT_READY,", "DSC_END,", "DSC_FRAME_TIME,", "DSC_RESYNC"),
                  "session record kinds only append")
    require(demo_h, '#define DEMO_TRAILER_MAGIC\t\t\t"OQ4DSUM1"', "summary trailer magic")
    for needle in ("void\t\t\tResetHashStrings();", "bool\t\t\tCloseWithTrailer( const idDict &summary );",
                   "static bool\t\tReadTrailer( const char *fileName, idDict &summary );",
                   "idHashIndex\t\tdemoStringHash;"):
        require(demo_h, needle, "demo file campaign API")

    demo_cpp = read("src/framework/DemoFile.cpp")
    build = between(demo_cpp, "static bool Demo_BuildTrailer", "bool idDemoFile::CloseWithTrailer", "trailer layout")
    require_order(build, ("length > DEMO_TRAILER_MAX_PAYLOAD", "CRC32_BlockChecksum( payload.GetDataPtr(), length )",
                          "memcpy( out, payload.GetDataPtr(), length );", "static_cast<unsigned int>( length ) >> shift",
                          "crc >> shift", "memcpy( out, DEMO_TRAILER_MAGIC, DEMO_TRAILER_MAGIC_LENGTH );"),
                  "payload, little-endian length, CRC-32, magic")
    trailer = between(demo_cpp, "bool idDemoFile::CloseWithTrailer", "bool idDemoFile::ReadTrailer", "trailer writer")
    require_order(trailer, ("writer.Finish( true );", "!writer.failed && built", "fwrite( trailer.Ptr(), 1, trailer.Num(), writer.file )",
                            "compressor->FinishCompress();", "f->Write( trailer.Ptr(), trailer.Num() )"),
                  "the raw trailer follows the block that ends the stream, or an older stream's compressor")
    reader = between(demo_cpp, "bool idDemoFile::ReadTrailer", "bool idDemoFile::ReadTimeline", "trailer reader")
    for needle in ("memcmp( footer + 8, DEMO_TRAILER_MAGIC, DEMO_TRAILER_MAGIC_LENGTH ) == 0",
                   "storedLength <= static_cast<unsigned int>( DEMO_TRAILER_MAX_PAYLOAD )",
                   "length <= fileLength - footerBytes",
                   "CRC32_BlockChecksum( payload.Ptr(), length ) == crc",
                   "count > MAX_DEMO_DICT_ENTRIES"):
        require(reader, needle, "bounded, checksummed trailer reader")
    require_order(reader, ("bytes.Attach( file );", "bytes.Seek( fileLength - footerBytes )"),
                  "the trailer is found from the end of a file of any size")
    info = between(demo_cpp, "bool idDemoFile::FileInfo", "bool idDemoFile::ReadTimeline", "file info")
    require_order(info, ("source.Attach( file );", "bytes = source.length;", "timestamp = file->Timestamp();"),
                  "a demo's size is measured past 2 GiB")
    library = read("src/framework/Session_demo.cpp")
    require(library, "idDemoFile::FileInfo( entry.path.c_str(), fileBytes, entry.timestamp )",
            "the library lists a recording of any size")
    reject(between(library, "static void DemoProbeEntry", "static void Session_CycleDemoAutoTrack", "library probe"),
           "fileSystem->ReadFile( entry.path.c_str(), NULL", "the library measuring a demo with an int")
    writer = between(demo_cpp, "void idDemoFile::WriteHashString", "void idDemoFile::ReadDict", "hash-string writer")
    require(writer, "demoStringHash.First( key )", "hashed string lookup")
    require(writer, "demoStringHash.Add( key, demoStrings.Num() );", "hash index kept in step")
    reject(writer, "for ( int i = 0 ; i < demoStrings.Num() ; i++ )", "linear hash-string search")
    reset = between(demo_cpp, "void idDemoFile::ResetHashStrings", "static bool Demo_BuildTrailer", "hash reset")
    require(reset, "demoStrings.DeleteContents( true );", "string table reset")
    require(reset, "demoStringHash.Clear();", "string index reset")


def validate_recorder() -> None:
    session = read("src/framework/Session.cpp")
    demo = read("src/framework/Session_demo.cpp")
    render_system = read("src/renderer/RenderSystem.cpp")

    unload = between(session, "void idSessionLocal::UnloadMap() {", "static void Session_BuildLevelLoadCacheSettings", "UnloadMap")
    require_order(unload, ("StopPlayingRenderDemo();", "renderDemoRecordState == RENDER_DEMO_RECORD_RECORDING",
                           "idAsyncNetwork::IsActive()", "StopRecordingRenderDemo();", "SuspendRenderDemoRecording();",
                           "game->MapShutdown();"),
                  "SP recordings suspend before teardown; MP recordings keep one map")
    reject(unload, "if ( writeDemo ) {\n\t\tStopRecordingRenderDemo();", "historical stop at every unload")

    stop = between(session, "void idSessionLocal::StopInternal( bool preserveWipe, bool forShutdown ) {", "idSessionLocal::Shutdown", "StopInternal")
    require_order(stop, ("UnloadMap();", "renderDemoRecordState == RENDER_DEMO_RECORD_SUSPENDED", "StopRecordingRenderDemo();"),
                  "leaving the game ends a campaign recording")
    # Shutdown stops through the shutdown variant, which skips the menu re-prime
    # but runs the same teardown that ends a suspended campaign recording.
    shutdown = between(session, "void idSessionLocal::Shutdown() {", "SetPlayingSoundWorld( NULL );", "Shutdown")
    require_order(shutdown, ("StopInternal( false, true );", "IsRenderDemoRecording()", "StopRecordingRenderDemo();"),
                  "quitting finalizes an armed recording")

    execute = between(session, "void idSessionLocal::ExecuteMapChange( bool noFadeWipe ) {", "LoadGame_f", "ExecuteMapChange")
    require_order(execute, ('renderDemoNextSegmentReason = "start";', 'renderDemoNextSegmentReason = "load";',
                            'renderDemoNextSegmentReason = "level";', "UnloadMap();", "mapSpawned = true;",
                            "ContinueRenderDemoAfterMapChange();"),
                  "each spawned level resumes the recording as a segment")
    require(session, 'renderDemoNextSegmentReason = "restart";', "difficulty restart segment reason")

    draw = between(session, "} else if ( mapSpawned ) {", "guiRetainedReleasing->Redraw( presentationTime );", "gameplay draw")
    require_order(draw, ("gameDraw = game->Draw( GetLocalClientNum() );", "if ( writeDemo ) {",
                         "EndRenderDemoRecordFrame();"),
                  "only gameplay draws end recorded frames")
    end_record = between(demo, "void idSessionLocal::EndRenderDemoRecordFrame", "void idSessionLocal::BeginRenderDemoSegment",
                         "frame end")
    require_order(end_record, ("renderSystem->WriteDemoPics();", "WriteInt( DS_SESSION );", "WriteInt( DSC_FRAME_TIME );",
                               "WriteInt( deltaUS );", "renderSystem->WriteDemoEndFrame();", "renderDemoRecordFrames++;"),
                  "a v13 frame ends with its 2D, its time, then DC_END_FRAME")
    end_frame = between(render_system, "void idRenderSystemLocal::EndFrame", "void idRenderSystemLocal::", "EndFrame")
    reject(end_frame, "DC_END_FRAME", "EndFrame frame terminator")
    require(render_system, "void idRenderSystemLocal::WriteDemoEndFrame() {", "session-driven frame terminator")

    start = between(session, "void idSessionLocal::StartRecordingRenderDemo", "idSessionLocal::OpenRenderDemoRecordFile", "start recording")
    require_order(start, ('BeginRenderDemoSegment( "start" );', "RENDER_DEMO_RECORD_ARMED"),
                  "the current level starts the recording, or it arms for the next one")
    reject(start, "OpenForWriting", "an armed recording opens no file")
    open_file = between(session, "bool idSessionLocal::OpenRenderDemoRecordFile", "idSessionLocal::StopRecordingRenderDemo", "open file")
    require_order(open_file, ("OpenForWriting", "DS_VERSION", "OPENQ4_RENDERDEMO_CURRENT_VERSION",
                              'header.Set( "game", fileSystem->GetActiveGameDir() );',
                              'header.SetInt( "userCmdHz", common->GetUserCmdHz() );', "DSC_HEADER", "WriteDict( header );"),
                  "the stream starts with its version and header")
    stop_rec = between(session, "void idSessionLocal::StopRecordingRenderDemo", "idSessionLocal::StopPlayingRenderDemo", "stop recording")
    require_order(stop_rec, ("renderDemoRecordFile == NULL", "before any level loaded", "fileSystem->RemoveFile( path.c_str() );",
                             "DSC_END", 'summary.SetInt( "frames"', 'summary.SetInt( "durationMS", durationMS );',
                             'va( "segment%d", i )', '"%d %s %s %s %d"', "segment.startMS", "CloseWithTrailer( summary )"),
                  "an armed recording leaves no file; clean ones end with DSC_END and the trailer, "
                  "which gives the duration and each level's start time")

    segment = between(demo, "void idSessionLocal::BeginRenderDemoSegment", "void idSessionLocal::SuspendRenderDemoRecording", "segment writer")
    require_order(segment, ("renderDemoRecordFile == NULL && !OpenRenderDemoRecordFile()",
                            "renderDemoRecordFile->BeginSegment();", "DSC_SEGMENT );", "WriteDict( record );",
                            "writeDemo = renderDemoRecordFile;",
                            "sw->StartWritingDemo( writeDemo );", "rw->StartWritingDemo( writeDemo );", "DSC_SEGMENT_READY"),
                  "a segment stands alone: its own block and strings from its record on, full sound and world state")
    reject(segment, "ResetHashStrings();", "a string table reset after the segment record, which v14 moved before it")
    cont = between(demo, "void idSessionLocal::ContinueRenderDemoAfterMapChange", "void idSessionLocal::PrintRenderDemoRecordStatus", "continue")
    require_order(cont, ("IsMultiplayer()", "multiViewDemo.IsPlaying()", "StopRecordingRenderDemo();", "BeginRenderDemoSegment("),
                  "only single-player levels continue a campaign recording")
    require(demo, 'AddCommand( "demoRecordStatus"', "recording status command")


def validate_player() -> None:
    session = read("src/framework/Session.cpp")
    demo = read("src/framework/Session_demo.cpp")

    advance = between(session, "void idSessionLocal::AdvanceRenderDemo( bool singleFrameOnly ) {", "idSessionLocal::Draw", "AdvanceRenderDemo")
    require(advance, "ds == DS_SESSION && renderdemoVersion >= OPENQ4_RENDERDEMO_SESSION_VERSION", "version-gated session records")
    require(advance, "malformed session record; playback stopped safely", "nonfatal session records")
    require(advance, "renderDemoKnownDurationMS = RenderDemoCurrentTimeMS();", "frame-clock duration")

    start = between(session, "void idSessionLocal::StartPlayingRenderDemo", "idSessionLocal::TimeRenderDemo", "start playback")
    require_order(start, ("Session_RenderDemoContentMatches( demoName.c_str(), refusal )", "return;",
                          "StopRecordingRenderDemo();", "Stop();", "ResetRenderDemoPlaybackSession();"),
                  "the campaign gate refuses before anything is torn down")

    records = between(demo, "bool idSessionLocal::ProcessRenderDemoSessionRecord", "bool idSessionLocal::SeekRenderDemoSegment", "session records")
    require(records, "userCmdHz < 10 || userCmdHz > 1000", "bounded tic rate")
    require(records, "renderDemoFrameClock = true;", "frame-clock timeline")
    require_order(records, ("const bool segmentOwnsItsRecord = renderdemoVersion >= OPENQ4_RENDERDEMO_BLOCK_VERSION;",
                            "( record == DSC_SEGMENT || record == DSC_RESYNC ) && segmentOwnsItsRecord",
                            "readDemo->ResetHashStrings();", "idDict dict;",
                            "case DSC_SEGMENT:", "if ( !segmentOwnsItsRecord ) {", "readDemo->ResetHashStrings();"),
                  "a v14 segment's strings begin with its record; older ones after it")
    require_order(records, ("case DSC_SEGMENT:", "readDemo->ResetHashStrings();", 'dict.GetInt( "frame", "-1" ) != numDemoFrames',
                            "CloseRenderDemoLevelLoad();", "sw->StopAllSounds();", "declManager->BeginLevelLoad();",
                            "renderSystem->BeginLevelLoad();", "soundSystem->BeginLevelLoad();", "renderDemoLevelLoadOpen = true;"),
                  "segments reset strings, check frame counts and open the level's media load")
    require_order(records, ("case DSC_SEGMENT_READY:", "CloseRenderDemoLevelLoad();", "case DSC_END:", "finished = true;"),
                  "ready closes the media load; the end stops reading before the trailer")
    close = between(demo, "void idSessionLocal::CloseRenderDemoLevelLoad", "bool idSessionLocal::ProcessRenderDemoSessionRecord", "close load")
    require_order(close, ("renderSystem->EndLevelLoad();", "soundSystem->EndLevelLoad(", "declManager->EndLevelLoad();",
                          "bse->EndLevelLoad();"),
                  "purge order matches ExecuteMapChange")

    sound = read("src/sound/snd_world.cpp")
    resolver = between(sound, "idSoundEmitter* idSoundWorldLocal::DemoEmitterForIndex", "idSoundEmitter* idSoundWorldLocal::EmitterForIndex", "demo emitters")
    require(resolver, "return emitters.Num() > 0 ? emitters[0] : NULL;", "demo slot zero is localSound")
    sound_commands = between(sound, "bool idSoundWorldLocal::ProcessDemoCommand", "idSoundWorldLocal::AVIOpen", "sound demo reader")
    if sound_commands.count("DemoEmitterForIndex( index )") != 5:
        raise AssertionError("update, start, modify, stop and fade must resolve demo emitters, localSound included")
    require(between(sound_commands, "case SCMD_FREE:", "case SCMD_UPDATE:", "free"), "EmitterForIndex( index )",
            "the never-freed localSound stays outside SCMD_FREE")

    time = between(demo, "static int DemoCurrentRenderTimeMS", "struct demoRenderSessionInfo_t", "timeline")
    require(time, "session.RenderDemoCurrentTimeMS()", "one timeline for every demo")
    current = between(demo, "int idSessionLocal::RenderDemoCurrentTimeMS", "bool idSessionLocal::CompleteRenderDemoFrame",
                      "current time")
    require(current, "renderDemoFrameTimeUS", "monotonic campaign timeline from frame times")
    require(demo, "static_cast<int64>( frames ) * USERCMD_PER_DEMO_FRAME * 1000 / userCmdHz",
            "a pre-v13 frame is two tics")

    markers = between(demo, "bool idSessionLocal::SeekRenderDemoSegment", "idStr idSessionLocal::RenderDemoSegmentLabel", "markers")
    require(markers, "RESTART_LEVEL_WINDOW_MS", "previous level restarts the current one first")
    require(markers, "renderDemoPlaySegments[i].startMS", "markers seek to each level's recorded start time")
    reject(markers, "RenderDemoFramesToMS", "level starts computed as two tics a frame")
    require(markers, "return SeekDemoMS( target );", "markers seek through the shared controller")
    require(demo, "renderPlaying && renderDemoFrameClock && renderDemoPlaySegments.Num() > 1", "level marker buttons")
    require(demo, "SeekRenderDemoSegment( !idStr::Icmp( cmd, \"demoMarkerNext\" ) ? 1 : -1 );", "menu level markers")


def validate_library() -> None:
    demo = read("src/framework/Session_demo.cpp")
    probe = between(demo, "static void DemoProbeEntry", "static void Session_CycleDemoAutoTrack", "library probe")
    require(probe, "streamVersion >= OPENQ4_RENDERDEMO_SESSION_VERSION", "campaign probe version gate")
    require(probe, 'entry.format = DemoLocalized( "#str_41576" );', "campaign demo kind")
    require_order(probe, ("sessLocal.IsRenderDemoRecording() && !recordingPath.Icmp( entry.path )",
                          'DemoLocalized( "#str_41581" )', "!DemoRecordedContentMatches( info.header )",
                          'DemoLocalized( "#str_41577" )', 'DemoLocalized( "#str_41578" )', "!info.summarized",
                          'DemoLocalized( "#str_41579" )'),
                  "recording, other-campaign and interrupted entries are described honestly")
    require_order(probe, ("const bool beingRecorded = sessLocal.IsRenderDemoRecording()", "if ( DemoEntryCanDelete( entry.path ) ) {",
                          "if ( !beingRecorded ) {", "entry.capabilities |= DEMO_CAP_DELETE;"),
                  "the file being recorded is never offered for deletion")
    info = between(demo, "static bool DemoReadRenderSessionInfo", "static idStr DemoCampaignName", "session info probe")
    require(info, "probe.OpenForReading( path, false, true )", "quiet bounded probe")
    require(info, "idDemoFile::ReadTrailer( path, info.summary )", "trailer-backed duration")


def validate_renderer() -> None:
    tr_local = read("src/renderer/tr_local.h")
    require_order(tr_local, ("DC_UPDATE_EFFECTDEF,", "DC_STOP_EFFECTDEF,", "DC_DELETE_EFFECTDEF,", "DC_GUI_SURFACE"),
                  "render-demo commands only append")

    gui = read("src/renderer/GuiModel.cpp")
    excluded = between(gui, "static bool R_GuiDemoSurfaceIsExcluded", "static int R_DemoRetainedLayerSlot", "2D exclusion")
    require(excluded, "material->GetSort() >= SS_POST_PROCESS", "scene composition stays out of recorded 2D")
    for prefix in ('"_retainedAtlas/"', '"_retainedLayer/"', '"_retainedMask/"', '"_retainedGenerated/"', '"_retainedBlur/"'):
        require(excluded, prefix, "runtime-only retained images")
    emit = between(gui, "void idGuiModel::EmitFullScreen( void ) {", "viewDef = (viewDef_t *)R_ClearedFrameAlloc", "EmitFullScreen")
    require(emit, "R_DemoGuiTarget()", "every flushed screen batch is recorded")
    append = between(gui, "void idGuiModel::AppendForDemoScaled", "bool idGuiModel::IsEmpty", "layer splice")
    require_order(append, ('"_retainedLayer/"', "AppendForDemoScaled( *content, layerOpacity );", "R_GuiDemoSurfaceIsExcluded"),
                  "retained layer composites record as their content")
    writer = between(gui, "void idGuiModel::WriteToDemo( idDemoFile *demo, const idGuiModel *previous )", "bool idGuiModel::ReadFromDemo", "writer")
    require(writer, "demo->WriteUnsignedChar( 0 );\t\t// as the previous frame drew it", "unchanged surfaces cost one byte")
    reader = between(gui, "bool idGuiModel::ReadSurfacesFromDemo", "void idGuiModel::Swap", "v11 reader")
    for needle in ("repeats a surface the previous frame did not have", "invalid vertex layout",
                   "index < 0 || index >= numVerts", "( 1 << 20 ) - verts.Num()"):
        require(reader, needle, "bounded v11 2D reader")

    render_system = read("src/renderer/RenderSystem.cpp")
    pics = between(render_system, "void idRenderSystemLocal::WriteDemoPics() {", "void idRenderSystemLocal::WriteDemoEndFrame", "WriteDemoPics")
    require_order(pics, ("demoLastGuiModelValid ? demoLastGuiModel : NULL", "demoLastGuiModel->Swap( *demoFrameGuiModel );"),
                  "frames compare against the frame written before")
    clear = between(render_system, "void idRenderSystemLocal::ClearRenderTarget", "idRenderSystemLocal::ResolveMSAA", "clear")
    require(clear, "layerContent->Clear();", "recorded layer content resets with its target")
    world_demo = read("src/renderer/RenderWorld_demo.cpp")
    start = between(world_demo, "void\t\tidRenderWorldLocal::StartWritingDemo", "void idRenderWorldLocal::StopWritingDemo", "segment start")
    require(start, "demoGuiSurfaceChecksums.Clear();", "in-world GUIs rewritten per segment")
    require(start, "tr.demoLastGuiModelValid = false;", "2D written in full per segment")
    require(world_demo, "case DC_GUI_SURFACE:", "in-world GUI playback")
    require(world_demo, "in-world GUI record before render demo v11", "in-world GUI version gate")

    gui_surf = read("src/renderer/tr_guisurf.cpp")
    require_order(gui_surf, ("world->DemoGuiSurface( entityDef->index, entityGui )", "gui->Redraw(",
                             "tr.guiRecursionLevel == 1 && !tr.viewDef->isSubview", "world->WriteGuiSurface(",
                             "emitted->EmitToCurrentView("),
                  "playback draws a recorded in-world GUI; recording writes the main view's")

    retained = read("src/ui/RetainedUI.cpp")
    require(retained, "static bool RetainedRecordingRenderDemo() { return session != NULL && session->writeDemo != NULL; }",
            "retained host sees recordings")
    for needle in ("bool CanCacheLayers() const override { return !RetainedRecordingRenderDemo(); }",
                   "ui_retainedReplay.GetBool() && !RetainedRecordingRenderDemo()",
                   "ui_retainedSourceCache.GetBool() && !RetainedRecordingRenderDemo()"):
        require(retained, needle, "retained HUD draws replayable geometry while recording")
    if retained.count("RetainedAtlasActive()") < 4:
        raise AssertionError("every coverage-atlas use must go through RetainedAtlasActive()")


def validate_joints() -> None:
    """v12 joint records: exact integer prediction, one shared history, checksummed."""
    world_demo = read("src/renderer/RenderWorld_demo.cpp")
    local_h = read("src/renderer/RenderWorld_local.h")
    for needle in ("struct demoJointHistory_t {", "bool\t\t\t\t\thasPrevious = false;",
                   "void\t\t\t\t\tWriteDemoJoints( qhandle_t handle, const idJointMat *joints, int numJoints );",
                   "bool\t\t\t\t\tReadDemoJoints( qhandle_t handle, idJointMat *joints, int numJoints );",
                   "void\t\t\t\t\tResetDemoJointHistory( qhandle_t handle );\t// -1: all"):
        require(local_h, needle, "render world joint history")
    for needle in ("const byte DEMO_JOINTS_RAW = 0;", "const byte DEMO_JOINTS_PREDICTED = 1;",
                   "static_assert( sizeof( idJointMat ) == DEMO_JOINT_WORDS * sizeof( unsigned int )"):
        require(world_demo, needle, "joint record layout")

    # prediction runs on the words as integers, so every platform decodes the same bits
    prediction = between(world_demo, "ID_INLINE unsigned int R_DemoJointPrediction", "// Keeps what was just written", "prediction")
    require(prediction, "return last + ( last - history.previous[word] );", "linear integer prediction")
    reject(prediction, "float", "floating-point prediction")
    store = between(world_demo, "void R_DemoStoreJointHistory", "ID_INLINE void R_DemoPutWord", "history update")
    require_order(store, ("history.numJoints == numJoints && history.current.Num() == numWords",
                          "keepUnmovedSteps && history.hasPrevious",
                          "memcmp( words + first, current, jointBytes ) != 0",
                          "memcpy( history.previous.Ptr() + first, current, jointBytes );",
                          "memcpy( current, words + first, jointBytes );", "return;",
                          "history.previous.Swap( history.current );", "history.hasPrevious = true;",
                          "history.hasPrevious = false;", "memcpy( history.current.Ptr(), words"),
                  "a history keeps the last record and the one before it at the same joint count; "
                  "from v13 a joint that did not move keeps its last step")

    entity_writer = between(world_demo, "void\tidRenderWorldLocal::WriteRenderEntity", "bool\tidRenderWorldLocal::ReadRenderEntity", "entity writer")
    # The written count drops to zero for an entity with no joint array, so the
    # count and the coder's payload always agree.
    require_order(entity_writer, ("const int serializedJoints = ( ent->numJoints > 0 && ent->joints != NULL ) ? ent->numJoints : 0;",
                                  "WriteInt( serializedJoints );",
                                  "WriteDemoJoints( handle, ent->joints, serializedJoints );"),
                  "entity joints go through the joint coder")
    reject(entity_writer, "WriteFloat( data[j] )", "raw joint floats in the entity writer")
    entity_reader = between(world_demo, "bool\tidRenderWorldLocal::ReadRenderEntity", "UpdateEntityDef( index, &ent );", "entity reader")
    require_order(entity_reader, ("Mem_Alloc16( ent.numJoints * sizeof( ent.joints[0] ) )",
                                  "ReadDemoJoints( index, ent.joints, ent.numJoints )",
                                  "R_FreeRenderDemoEntityPayload( ent, demoDecals, demoOverlay );"),
                  "a failed joint record frees the entity payload")

    writer = between(world_demo, "void idRenderWorldLocal::WriteDemoJoints", "bool idRenderWorldLocal::ReadDemoJoints", "joint writer")
    require_order(writer, ("history == NULL || history->numJoints != numJoints", "out[0] = DEMO_JOINTS_RAW;",
                           "memcmp( words + first, history->current.Ptr() + first",
                           "( residual << 1 ) ^ ( 0u - ( residual >> 31 ) )", "out[0] = DEMO_JOINTS_PREDICTED;",
                           "R_DemoJointChecksum( words, numWords )", "R_DemoStoreJointHistory( *history, words, numJoints, true );"),
                  "raw without a matching history, else moved joints' zigzagged residuals and a checksum")
    reader = between(world_demo, "bool idRenderWorldLocal::ReadDemoJoints", "/*\n==============\nProcessDemoCommand", "joint reader")
    require_order(reader, ("session->renderdemoVersion < OPENQ4_RENDERDEMO_JOINT_PREDICTION_VERSION",
                           "R_DemoReadFloat( demo, data[j] )", "return true;"),
                  "older demos keep their raw joint floats")
    require_order(reader, ("DEMO_JOINTS_RAW ) {", "R_DemoGetWord( demoJointBuffer.Ptr() + i * 4 )",
                           "history->numJoints = 0;", "DEMO_JOINTS_PREDICTED ) {"),
                  "a raw record starts a fresh history, as the recording's does, so a reused handle never "
                  "predicts from the entity that had it before")
    for needle in ("predicts joints it never recorded", "joint payload of %d bytes is out of range",
                   "( shift == 28 && *cursor > 0x0Fu )", "malformed joint residual", "joint payload has trailing bytes",
                   "joints do not match their checksum", "unknown joint record %d"):
        require(reader, needle, "bounded, verified joint reader")
    require_order(reader, ("R_DemoJointChecksum( words, numWords )", "memcpy( joints, words",
                           "R_DemoStoreJointHistory( *history, words, numJoints,",
                           "session->renderdemoVersion >= OPENQ4_RENDERDEMO_FRAME_TIME_VERSION );"),
                  "playback keeps the verified joints as its history, by the stream's own version's rule")

    # both sides drop the history at the same stream point, DC_LOADMAP
    load_writer = between(world_demo, "void\tidRenderWorldLocal::WriteLoadMap", "void\tidRenderWorldLocal::WriteVisibleDefs", "WriteLoadMap")
    require_order(load_writer, ("this != session->rw", "WriteInt( DC_LOADMAP );", "ResetDemoJointHistory( -1 );"),
                  "a recorded map load or segment start drops the joint history")
    load_reader = between(world_demo, "case DC_LOADMAP: {", "case DC_RENDERVIEW:", "DC_LOADMAP reader")
    require_order(load_reader, ("ResetDemoJointHistory( -1 );", "InitFromMap( header.mapname )"),
                  "playback drops the joint history at the same point")
    delete_reader = between(world_demo, "case DC_DELETE_ENTITYDEF:", "case DC_UPDATE_LIGHTDEF:", "DC_DELETE_ENTITYDEF reader")
    reject(delete_reader, "ResetDemoJointHistory", "playback must keep history across the delete before each rewrite")
    free_defs = between(read("src/renderer/RenderWorld_load.cpp"), "void idRenderWorldLocal::FreeDefs() {", "generateAllInteractionsCalled = false;", "FreeDefs")
    require(free_defs, "ResetDemoJointHistory( -1 );", "the history goes with the world's entities")
    free_entity = between(read("src/renderer/RenderWorld.cpp"), "void idRenderWorldLocal::FreeEntityDef", "GetRenderEntity", "FreeEntityDef")
    require_order(free_entity, ("FreeDemoGuiSurfaces( entityHandle );", "session->writeDemo != NULL && this == session->rw",
                                "ResetDemoJointHistory( entityHandle );"),
                  "only a recording drops a freed handle's history")


def validate_frame_timing() -> None:
    """v13: every drawn gameplay frame is recorded with its time; nothing holds the game to 30 Hz."""
    session = read("src/framework/Session.cpp")
    demo = read("src/framework/Session_demo.cpp")

    frame = between(session, "void idSessionLocal::Frame() {", "idSessionLocal::RunGameTic", "Session Frame")
    require(frame, "const int captureTics = aviCaptureMode ? com_aviDemoTics.GetInteger() : VideoCapture_FixedTicsPerFrame();",
            "aviDemo and fixed-rate video capture set the tics a frame")
    require(frame, "const bool shouldWaitForGameTic = captureTics > 0;", "only fixed-rate capture waits for tics")
    for needle in ("minTic = lastGameTic + USERCMD_PER_DEMO_FRAME", "minTic = lastDemoTic + USERCMD_PER_DEMO_FRAME",
                   "numCmdsToRun < fixedTic", "if ( timeHitch && writeDemo )", "int fixedTic = USERCMD_PER_DEMO_FRAME"):
        reject(frame, needle, "a recording or playback holding the game to two tics a frame")

    end_record = between(demo, "void idSessionLocal::EndRenderDemoRecordFrame", "void idSessionLocal::BeginRenderDemoSegment",
                         "frame end")
    require_order(end_record, ("renderDemoRecordFrames > 0", "renderDemoRecordLastFrameDraw == renderDemoDrawSerial - 1",
                               "now - renderDemoRecordLastFrameClockUS", "MAX_RECORDED_FRAME_US",
                               "1000000 / Max( 1, common->GetUserCmdHz() )"),
                  "a frame is the real time since the draw before it, or one tic after a menu, pause or load")
    require(session, "renderDemoDrawSerial++;", "draws are counted")
    segment = between(demo, "void idSessionLocal::BeginRenderDemoSegment", "void idSessionLocal::SuspendRenderDemoRecording",
                      "segment writer")
    require(segment, "renderDemoRecordLastFrameDraw = idMath::INT_MIN;", "a level load is no time on the timeline")

    records = between(demo, "bool idSessionLocal::ProcessRenderDemoSessionRecord", "bool idSessionLocal::SeekRenderDemoSegment",
                      "session records")
    require_order(records, ("if ( record == DSC_FRAME_TIME ) {", "!renderDemoTimedFrames",
                            "deltaUS < 0 || deltaUS > MAX_FRAME_TIME_US || renderDemoPendingFrameDeltaUS >= 0",
                            "renderDemoPendingFrameDeltaUS = deltaUS;", "idDict dict;"),
                  "a bounded frame time, one per frame, read before any dictionary")
    require_order(records, ("case DSC_SEGMENT_READY:", "renderDemoPlayRealClockUS = -1.0;"),
                  "a level load during playback never fast-forwards the clock")
    complete = between(demo, "bool idSessionLocal::CompleteRenderDemoFrame", "void idSessionLocal::SyncRenderDemoPlayClock",
                       "frame completion")
    require_order(complete, ("renderDemoTimedFrames && deltaUS < 0", "return false;", "numDemoFrames++;",
                             "renderDemoFrameTimeUS += deltaUS;", "USERCMD_PER_DEMO_FRAME * 1000000 / userCmdHz"),
                  "v13 frames carry their time; older frames are two tics")
    elapsed = between(demo, "double idSessionLocal::RenderDemoPlaybackElapsedUS", "void idSessionLocal::EndRenderDemoRecordFrame",
                      "playback clock")
    require_order(elapsed, ("if ( aviCaptureMode ) {", "return RenderDemoCaptureStepUS();", "MAX_PLAYBACK_STEP_US",
                            "renderDemoPlayRealClockUS < 0.0"),
                  "capture steps fixed tics; real-time playback re-anchors and never jumps")
    sync = between(demo, "void idSessionLocal::SyncRenderDemoPlayClock", "double idSessionLocal::RenderDemoPlaybackElapsedUS",
                   "clock sync")
    require_order(sync, ("if ( aviCaptureMode ) {", "renderDemoFrameTimeUS ) - 0.5 * RenderDemoCaptureStepUS()",
                         "0.5 * ( static_cast<double>( renderDemoPrevFrameTimeUS ) +"),
                  "a sync puts the clock mid-interval, never on a frame boundary")
    require(demo, "com_aviDemoTics.GetInteger() * 1000000.0 / userCmdHz", "a captured frame is com_aviDemoTics tics")
    avi = between(session, "void idSessionLocal::AVIRenderDemo", "idSessionLocal::AVICmdDemo", "AVIRenderDemo")
    require_order(avi, ("BeginAVICapture( demoName.c_str() ) ;", "SyncRenderDemoPlayClock();"),
                  "capture starts mid-interval")
    end_record_segments = between(demo, "void idSessionLocal::EndRenderDemoRecordFrame",
                                  "void idSessionLocal::BeginRenderDemoSegment", "frame end")
    require(end_record_segments, "i >= 0 && renderDemoRecordSegments[i].startMS < 0; i--",
            "every level begun since the last frame, an empty one included, starts at this frame")

    advance = between(session, "void idSessionLocal::AdvanceRenderDemo( bool singleFrameOnly ) {", "idSessionLocal::Draw",
                      "AdvanceRenderDemo")
    require_order(advance, ("RenderDemoPlaybackElapsedUS()", "if ( renderDemoPaused ) {", "renderDemoPlayClockUS +=",
                            "renderDemoFrameTimeUS ) > renderDemoPlayClockUS", "RENDER_DEMO_MAX_FRAMES_PER_UPDATE",
                            "CompleteRenderDemoFrame()", "framesLeft = 0;", "SyncRenderDemoPlayClock();"),
                  "playback reads every frame the clock has passed and shows the first one still ahead of it")
    reject(advance, "latchedTicNumber % USERCMD_PER_DEMO_FRAME", "playback paced on the tic counter")
    probe = between(demo, "static int DemoSummaryDurationMS", "static double DemoClockUS", "library duration")
    require_order(probe, ("OPENQ4_RENDERDEMO_FRAME_TIME_VERSION", 'summary.GetInt( "durationMS", "-1" )',
                          "Session_RenderDemoFramesToMS( frames - 1"),
                  "the library reads a v13 duration, and older ones from their frames")


def validate_block_container() -> None:
    """v14: checked blocks on a timeline, files past 2 GiB, keyframes, direct seeks, a recording that ends itself."""
    codec_h = read("src/framework/DemoBlockCodec.h")
    for needle in ("const uint32_t\tMAGIC\t\t\t= 0x4234514Fu;", "const int\t\tHEADER_BYTES\t= 52;",
                   "const uint32_t\tMAX_RAW_BYTES\t= 1u << 20;", "const uint32_t\tWINDOW_BYTES\t= 2u << 20;",
                   "const size_t\tTARGET_RAW_BYTES = 128 * 1024;"):
        require(codec_h, needle, "block container constants")
    require_order(codec_h, ("CODEC_STORED\t\t= 0,", "CODEC_LONG_RANGE\t= 1"), "block codecs only append")
    require_order(codec_h, ("FLAG_RESET\t\t\t= 1 << 0,", "FLAG_SEGMENT_START\t= 1 << 1,", "FLAG_FRAME_END\t\t= 1 << 2,",
                            "FLAG_STREAM_END\t\t= 1 << 3,", "FLAG_UNTIMED\t\t= 1 << 4,", "FLAG_KEYFRAME\t\t= 1 << 5,"),
                  "block flags only append")
    reject(codec_h, "idlib", "an engine dependency in the block container")
    codec = read("src/framework/DemoBlockCodec.cpp")
    read_header = between(codec, "bool ReadHeader(", "uint32_t PayloadChecksum", "block header reader")
    for needle in ("Get32( in ) != MAGIC", "CRC32_BlockChecksum( in, HEADER_BYTES - 4 )", "header.flags & ~FLAG_KNOWN_MASK",
                   "header.rawBytes > MAX_RAW_BYTES", "return header.packedBytes == header.rawBytes;",
                   "header.packedBytes < header.rawBytes"):
        require(read_header, needle, "a block header is checked before anything it says is used")
    unpack = between(codec, "bool decoder_t::Unpack", "void PackJob", "block decoder")
    for needle in ("Zlib_Inflate( packed + 4, packedBytes - 4, layer.data(), layerBytes, true ) != ZLIB_OK",
                   "distance > WINDOW_BYTES", "distance > filled + produced", "matchBytes > rawBytes - produced",
                   "produced != rawBytes || literal != literalEnd"):
        require(unpack, needle, "the block decoder trusts nothing it has not checked")
    next_block = between(codec, "bool reader_t::NextBlock", "size_t reader_t::Read", "stream reader")
    require_order(next_block, ("ReadHeader( head, header )", "needReset && ( header.flags & FLAG_RESET ) == 0",
                               "PayloadChecksum( packed.data(), packed.size() ) != header.payloadCRC",
                               "decoder.Unpack( header.codec", "enteredKeyframe = keyframe;",
                               "if ( keyframe && !enteredKeyframe && !everyBlock ) {", "continue;"),
                  "header, then checksum, then decode; a seek lands only on a block that stands alone; a keyframe "
                  "met in order is decoded for the blocks after it and not handed out")
    walk = between(codec, "void ReadTimeline(", "reader_t::reader_t()", "timeline walk")
    require_order(walk, ("( header.flags & ( FLAG_KEYFRAME | FLAG_RESET ) ) == ( FLAG_KEYFRAME | FLAG_RESET )",
                         "( header.flags & FLAG_SEGMENT_START ) != 0 || keyframe", "timeline.entries.push_back( entry );"),
                  "level starts and keyframes are the ways into a recording")

    demo_h = read("src/framework/DemoFile.h")
    require_order(demo_h, ("DEMO_SCHEME_NONE\t\t= 0;", "DEMO_SCHEME_LZW\t\t= 1;", "DEMO_SCHEME_LZSS\t\t= 2;",
                           "DEMO_SCHEME_HUFFMAN\t= 3;", "DEMO_SCHEME_BLOCKS\t= 4;"), "stream schemes only append")
    for needle in ("void\t\t\tBeginSegment();", "void\t\t\tEndFrame( int deltaUS );", "bool\t\t\tWriteFailed() const;",
                   "static bool\t\tReadTimeline( const char *fileName, demoTimeline_t &timeline );",
                   "void\t\t\tBeginKeyframe();", "void\t\t\tEndKeyframe();",
                   "bool\t\t\tSeekToEntry( const demoTimelineEntry_t &entry );", "int64\t\t\tDamagedAt() const;",
                   "bool\t\t\tIsOpen() const { return compressor != NULL || blocks != NULL; }"):
        require(demo_h, needle, "block container API")

    demo_cpp = read("src/framework/DemoFile.cpp")
    alloc = between(demo_cpp, "idCompressor *idDemoFile::AllocCompressor", "bool idDemoFile::OpenForReading", "older schemes")
    for scheme in ("DEMO_SCHEME_NONE", "DEMO_SCHEME_LZW", "DEMO_SCHEME_LZSS", "DEMO_SCHEME_HUFFMAN"):
        require(alloc, f"case {scheme}:", "every older stream still reads")
    large = between(demo_cpp, "static bool Demo_Seek64", "struct demoBlockReader_t", "64-bit file access")
    for needle in ("_fseeki64( file, offset, SEEK_SET )", "fseeko( file, static_cast<off_t>( offset ), SEEK_SET )",
                   "looseLength > idMath::INT_MAX || looseLength == length"):
        require(large, needle, "a demo is addressed past 2 GiB")
    writer = between(demo_cpp, "struct demoBlockWriter_t {", "struct demoBlockState_t {", "block writer")
    run = between(writer, "void Run() {", "void StartWorker() {", "worker")
    require(run, "idDemoBlock::PackJob( encoder, level, *job );", "the worker packs")
    reject(run, "fwrite", "the worker thread writing the file")
    require_order(writer, ("void WriteJob( idDemoBlock::job_t *job ) {", "fwrite( head, 1, sizeof( head ), file )",
                           'Fail( "a block could not be written; the disk may be full" );', "void Flush() {", "fflush( file )"),
                  "the game thread writes whole blocks, flushes them and records a failure")
    require(writer, "behind = inputBytes > DEMO_BLOCK_MAX_QUEUED_BYTES;", "the game waits only when the worker is far behind")
    open_write = between(demo_cpp, "bool idDemoFile::OpenForRepacking", "void idDemoFile::Close()", "open for writing")
    require_order(open_write, ("scheme != DEMO_SCHEME_BLOCKS", "fileSystem->CloseFile( f );", 'fopen( fullPath.c_str(), "wb" )',
                               "wrapper[DEMO_MAGIC_LENGTH + 0] = static_cast<byte>( DEMO_SCHEME_BLOCKS );",
                               "demo_recordThread.GetBool()"),
                  "a recording writes the block container directly")

    session = read("src/framework/Session.cpp")
    demo = read("src/framework/Session_demo.cpp")
    end_record = between(demo, "void idSessionLocal::EndRenderDemoRecordFrame", "void idSessionLocal::WriteRenderDemoKeyframe",
                         "frame end")
    require_order(end_record, ("renderSystem->WriteDemoEndFrame();", "writeDemo->EndFrame( deltaUS );",
                               "demo_recordKeyframeSeconds.GetInteger()",
                               "renderDemoRecordTimeUS - renderDemoRecordKeyframeUS >=", "WriteRenderDemoKeyframe();",
                               "CheckRenderDemoRecordHealth();"),
                  "a whole frame goes onto the block timeline; a keyframe follows it when one is due; then the "
                  "recording's health is looked at")
    keyframe = between(demo, "void idSessionLocal::WriteRenderDemoKeyframe", "void idSessionLocal::CheckRenderDemoRecordHealth",
                       "keyframe writer")
    require_order(keyframe, ('record.SetInt( "frame", renderDemoRecordFrames );', 'record.SetInt( "levelFrame", level.startFrame );',
                             'record.Set( "reason", "keyframe" );', "renderDemoRecordFile->BeginKeyframe();", "DSC_SEGMENT );",
                             "sw->StartWritingDemo( writeDemo );", "rw->WriteDemoKeyframe( false );", "DSC_SEGMENT_READY );",
                             "rw->WriteDemoKeyframe( true );", "renderDemoRecordFile->EndKeyframe();", "DSC_RESYNC );",
                             "renderDemoRecordKeyframeUS = renderDemoRecordTimeUS;"),
                  "a keyframe is a segment start in blocks of its own, its definitions after the record that ends the "
                  "level's load; the stream's strings start again after it")
    segment_writer = between(demo, "void idSessionLocal::BeginRenderDemoSegment", "void idSessionLocal::SuspendRenderDemoRecording",
                             "segment writer")
    require(segment_writer, "renderDemoRecordKeyframeUS = renderDemoRecordTimeUS;", "a level start counts as a way in")
    world_demo = read("src/renderer/RenderWorld_demo.cpp")
    world_keyframe = between(world_demo, "void idRenderWorldLocal::WriteDemoKeyframe", "// Entity handles a render demo may carry",
                             "render world keyframe")
    require_order(world_keyframe, ("this != session->rw || session->writeDemo == NULL", "if ( !definitions ) {", "WriteLoadMap();",
                                   "SetPortalState(", "return;", "entityDefs[i]->archived", "WriteRenderEntity(", "lightDefs[i]->archived", "WriteRenderLight(",
                                   "effectsDef[i]->archived", "WriteRenderEffect(", "ResetDemoJointHistory( -1 );",
                                   "demoGuiSurfaceChecksums.Clear();", "tr.demoLastGuiModelValid = false;"),
                  "a keyframe holds the level, its portals and every archived definition, and what follows it is "
                  "predicted from nothing before it")
    reject(world_keyframe, "archived = ", "a keyframe changing what the recording considers written")
    world_h = read("src/renderer/RenderWorld.h")
    require_order(world_h, ("virtual void\t\t\tDrawText(", "virtual void\t\t\tWriteDemoKeyframe( bool definitions ) = 0;", "};"),
                  "the keyframe entry is appended to the render world interface")
    for cvar in ("demo_recordKeyframeSeconds",):
        declaration = between(demo, f'"{cvar}"', ");", f"{cvar} declaration")
        require(declaration, "CVAR_NOCHEAT", "recorder cvars obey a cheat-free server")
    health = between(demo, "void idSessionLocal::CheckRenderDemoRecordHealth", "void idSessionLocal::BeginRenderDemoSegment",
                     "recording health")
    require_order(health, ("renderDemoRecordFile->WriteFailed()", "demo_recordMaxSizeMB.GetInteger()",
                           "demo_recordMinFreeMB.GetInteger()", 'Sys_GetDriveFreeSpace( cvarSystem->GetCVarString( "fs_savepath" ) )',
                           '"Recording %s ends here: %s"', "StopRecordingRenderDemo();"),
                  "a failed write, a size limit or a nearly full disk ends the recording cleanly, there and then")
    reject(health, "BufferCommandText", "a queued stop, which a waiting script would hold back")
    for cvar in ("demo_recordMinFreeMB", "demo_recordMaxSizeMB"):
        declaration = between(demo, f'"{cvar}"', ");", f"{cvar} declaration")
        require(declaration, "CVAR_NOCHEAT", "recorder cvars obey a cheat-free server")

    seek = between(demo, "bool idSessionLocal::SeekDemoMS", "bool idSessionLocal::SkipDemoMS", "seek")
    require_order(seek, ("const int targetEntry = RenderDemoTimelineEntryAt( target );",
                         "target < DemoCurrentRenderTimeMS( *this ) ||",
                         "targetEntry >= 0 && renderDemoPlayTimeline.entries[targetEntry].startFrame > numDemoFrames",
                         "renderDemoSeekRestartPending = true;", "renderDemoSeekJumpEntry = targetEntry;"),
                  "a seek back, or past a later way in, opens the file at the level start or keyframe before its target")
    processor = between(demo, "void idSessionLocal::ProcessRenderDemoSeekBudget", "bool idSessionLocal::SeekDemoMS", "seek processor")
    require_order(processor, ("renderDemoSeekRestartPending && renderDemoSeekJumpEntry >= 0",
                              "while ( readDemo != NULL && renderDemoFramePayloadPending ) {",
                              "JumpRenderDemoToEntry( entry )", "renderDemoSeekRestartPending = false;",
                              "AdvanceRenderDemo( true );", "if ( renderDemoSeekRestartPending ) {",
                              "StartPlayingRenderDemo( demoName );"),
                  "the frame being read ends, the file opens at the level, and only a recording without a "
                  "block timeline replays from its first frame")
    jump = between(demo, "bool idSessionLocal::JumpRenderDemoToEntry", "bool idSessionLocal::ResumeRenderDemoAfterDamage", "jump")
    require_order(jump, ("readDemo->SeekToEntry( entry )", "numDemoFrames = entry.startFrame;",
                         "renderDemoFrameTimeUS = entry.startTimeUS;", "renderDemoPendingFrameDeltaUS = -1;",
                         "renderDemoFramePayloadPending = false;"),
                  "a jump moves the frame count and the timeline to where the level or keyframe lies")
    resume = between(demo, "bool idSessionLocal::ResumeRenderDemoAfterDamage", "bool idSessionLocal::SeekRenderDemoSegment", "resume")
    require_order(resume, ("readDemo->DamagedAt()", "renderDemoPlayTimeline.entries[i].fileOffset <= damagedAt",
                           "JumpRenderDemoToEntry( i )", "frames %d to %d are lost"),
                  "after a damaged block playback goes on from the next level start or keyframe")
    at = between(demo, "int idSessionLocal::RenderDemoTimelineEntryAt", "bool idSessionLocal::JumpRenderDemoToEntry", "entry at")
    for needle in ("!readDemo->IsBlockStream()", "!renderDemoPlayTimelineValid",
                   "renderdemoVersion < OPENQ4_RENDERDEMO_BLOCK_VERSION"):
        require(at, needle, "only a v14 block recording with a timeline jumps")
    reset = between(demo, "void idSessionLocal::ResetRenderDemoPlaybackSession", "void idSessionLocal::CloseRenderDemoLevelLoad",
                    "playback reset")
    require_order(reset, ("idDemoFile::ReadTimeline( activeRenderDemoName.c_str(), renderDemoPlayTimeline )",
                          "renderDemoPlayTimeline.timed", "idDemoFile::ReadTrailer( activeRenderDemoName.c_str(), summary )",
                          'renderDemoPlayHeader.SetInt( "durationMS",', "if ( entry.keyframe ) {",
                          "renderDemoPlaySegments.Append( segment );"),
                  "a recording without its summary still has a length and its level starts from its blocks")
    records = between(demo, "bool idSessionLocal::ProcessRenderDemoSessionRecord", "int idSessionLocal::RenderDemoTimelineEntryAt",
                      "session records")
    require_order(records, ('const bool keyframe = !segment.reason.Icmp( "keyframe" );', 'dict.GetInt( "levelFrame"',
                            "renderDemoPlaySegments[index].map.IsEmpty()", "case DSC_RESYNC:"),
                  "a keyframe enters the level it belongs to, not a new one")
    advance = between(session, "void idSessionLocal::AdvanceRenderDemo( bool singleFrameOnly ) {", "idSessionLocal::Draw", "AdvanceRenderDemo")
    require_order(advance, ("if ( ds == DS_FINISHED ) {", "if ( ResumeRenderDemoAfterDamage() ) {", "continue;",
                            "if ( renderDemoFramePayloadPending ) {"),
                  "a damaged block is stepped over before the stream is treated as ended")
    require_order(advance, ("if ( !readDemo->IsBlockStream() || numDemoFrames <= 0 ) {", "ended before DC_END_FRAME",
                            "renderDemoFramePayloadPending = false;", "readDemo->IsBlockStream() && !readDemo->ReachedCleanEnd()",
                            "the recording was interrupted"),
                  "a block recording that was cut short ends as an interrupted recording, not a malformed one")
    probe = between(demo, "static bool DemoReadRenderSessionInfo", "static idStr DemoCampaignName", "session info probe")
    require_order(probe, ("info.streamVersion >= OPENQ4_RENDERDEMO_BLOCK_VERSION", "probe.ResetHashStrings();",
                          "probe.ReadDict( segment );", "idDemoFile::ReadTimeline( path, timeline )"),
                  "the library reads a v14 segment record with its own strings, and an interrupted recording's length")

    compress = between(session, "void idSessionLocal::CompressDemoFile", "idSessionLocal::StartNewGame", "compressDemo")
    require_order(compress, ("targetScheme < DEMO_SCHEME_NONE || targetScheme > DEMO_SCHEME_BLOCKS",
                             "demowrite.OpenForRepacking( compressedName, targetScheme )",
                             "targetScheme == DEMO_SCHEME_BLOCKS && demoread.IsBlockStream()",
                             "demowrite.CopyBlocksFrom( demoread )", "idDemoFile::ReadTrailer( fullDemoName.c_str(), summary )",
                             "demowrite.CloseWithTrailer( summary )"),
                  "a repack keeps a block recording's timeline and carries the summary over")

    meson = read("meson.build")
    require(meson, "files('tools/tests/native/DemoBlockCodecTest.cpp')", "native block container test")
    require(meson, "test('openq4-demo-block-codec', openq4_demo_block_codec_test", "native block container test registered")
    native = read("tools/tests/native/DemoBlockCodecTest.cpp")
    for needle in ("TestHeader();", "TestHostileLayers();", "TestDamagedPayloads();", "TestCuts();", "TestStreamDamage();",
                   "builder.BeginKeyframe( closed );", "from each of %zu keyframes"):
        require(native, needle, "native test covers headers, hostile and damaged payloads, cuts, stream damage and keyframes")


def validate_localization() -> None:
    for language in LANGUAGES:
        table = read(f"content/baseoq4/pak0/strings/{language}_openq4.lang")
        for key in CAMPAIGN_STRINGS:
            match = re.search(rf'"#str_{key}"\t"([^"]*)"', table)
            if match is None:
                raise AssertionError(f"{language}: missing #str_{key}")
            formats = re.findall(r"%[sd]", match.group(1))
            if key == 41578 and formats != ["%s"]:
                raise AssertionError(f"{language}: #str_41578 must keep one %s")
            if key == 41582 and formats != ["%d"]:
                raise AssertionError(f"{language}: #str_41582 must keep one %d")
            if key not in ( 41578, 41582 ) and formats:
                raise AssertionError(f"{language}: #str_{key} must not carry a format specifier")


def main() -> int:
    validate_format()
    validate_recorder()
    validate_player()
    validate_library()
    validate_renderer()
    validate_joints()
    validate_frame_timing()
    validate_block_container()
    validate_localization()
    print("campaign demo contracts: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
