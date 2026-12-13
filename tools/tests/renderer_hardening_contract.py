#!/usr/bin/env python3
"""Renderer hardening round of 28 November 2026: each fix stays in place.

Every check names a defect that was read out of the code and fixed, and fails
when the fix is taken back out. Most are source contracts (the defects need a
device limit, a malformed file or a session's worth of settings changes to
reach); the arithmetic ones are also run here.

Vulkan
- a full special, post, temporal-resolve or scene-scale pipeline set asks for
  the retirement the other sets take, and the special getters build nothing
  for a set with no room;
- strict pipeline lookups key on alpha to coverage, as the cache does;
- the upload memos are forgotten when an open recording meets another
  front-end frame;
- an index list larger than the frame ring is not refused before its resident
  copy is asked for;
- the world-depth clear stays inside the render area;
- a depth atlas the device cannot allocate is tried at half the size, once;
- a full sampler cache answers with the nearest sampler, not the first;
- a window with no extent does not fail a start or a mode change;
- the volumetric targets are not named through va() on the render thread.

OpenGL
- a device restart releases the save preview and the video capture ring;
- a scratch image that got fewer samples than it asked for is not reallocated
  for the same request;
- the exposure pyramid reaches one texel for every size up to 16384;
- a colour-mapping program that failed is not rebuilt at every swap;
- the soft-particle stage writes its uniforms through the value record.

Both renderers and the front end
- a fog light material with no stage is not read;
- MD3: the shader record is the file's, the model is constructed, a failed
  load is the default model, and frames stay inside the surface;
- a .proc that failed to load is not retained by the next load of it;
- prelight shadow indexes are checked against their vertices;
- an ASE material reference outside the list is not followed;
- a converter that left a surface without geometry fails the load;
- an MD5 joint's parent comes before it;
- geometry-sized scratch buffers leave the stack when they are large;
- a view entity from another view is not handed to the model;
- a model window in a GUI on a world surface does not render its scene from
  inside the view that shows the GUI.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FAILURES: list[str] = []


def read(relative: str) -> str:
    raw = (ROOT / relative).read_bytes()
    try:
        return raw.decode("utf-8").replace("\r\n", "\n")
    except UnicodeDecodeError:
        return raw.decode("latin-1").replace("\r\n", "\n")


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"missing function: {signature}")
    brace = source.find("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace + 1 : index]
    raise AssertionError(f"unterminated body for: {signature}")


def check(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def flat(text: str) -> str:
    return re.sub(r"\s+", " ", text)


def code_only(text: str) -> str:
    # comments and literals blanked in place, so offsets, lines and braces stay the code's
    pattern = r"//[^\n]*|/\*[\s\S]*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'"
    return re.sub(pattern, lambda match: re.sub(r"[^\n]", " ", match.group(0)), text)


def brace_depth(code: str, index: int) -> int:
    return code.count("{", 0, index) - code.count("}", 0, index)


def vulkan() -> None:
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")

    full = function_body(executor, "static bool VK_Exec_SpecialPipelineSetFull( void )")
    check('VK_Exec_PipelineSetFull( "special" )' in full, "a full special pipeline set must ask for the retirement")
    store = function_body(executor, "static VkPipeline VK_Exec_StoreSpecialPipeline(")
    check("VK_Exec_SpecialPipelineSetFull()" in store, "storing into a full special set must go through the recovery")
    lookups = re.findall(r"VkPipeline cached = VK_Exec_FindSpecialPipeline\([^;]*\);\n(.*)\n", executor)
    check(len(lookups) >= 11, f"expected the eleven special pipeline getters, found {len(lookups)}")
    for line in lookups:
        check("cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull()" in line and "return VK_NULL_HANDLE" in line,
              "a special pipeline getter builds a pipeline before asking whether the set has room")
    for name in ("post", "temporal resolve", "scene scale"):
        check(f'VK_Exec_PipelineSetFull( "{name}" )' in executor, f"the {name} pipeline set must recover when full")
    # the special set keys on kind and target, so its lit-particle slot holds one blend
    lit_particle = function_body(executor, "VkPipeline VK_Exec_CreateRTLitParticlePipeline(")
    refuse_blend = lit_particle.find("if ( blendBits != ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA ) )")
    check(0 <= refuse_blend < lit_particle.find("VK_Exec_FindSpecialPipeline( VK_SPECIAL_RT_LIT_PARTICLE, target )"),
          "the ray-traced lit-particle pipeline must refuse any blend but the one its cache slot holds")

    strict = function_body(executor, "static VkPipeline VK_GuiExecutor_GetPipelineStrict( int stateBits )")
    check(strict.count("entry.alphaToCoverage == alphaToCoverage") == 2,
          "both strict pipeline lookups must compare alpha to coverage")

    front = function_body(executor, "void VK_GuiExecutor_FrontEndFrame( int frameCount )")
    for memo in ("vertMemo", "idxMemo", "gpuSkinningMemo"):
        check(f"memset( vkExec.{memo}, 0, sizeof( vkExec.{memo} ) )" in front, f"a new front-end frame must forget {memo}")
    backend = read("src/renderer/Vulkan/vk_Backend.cpp")
    check("VK_GuiExecutor_FrontEndFrame( cmd->frameCount );" in backend, "the set-buffer command must announce its front-end frame")
    check(backend.count("!VK_Device_RecreateSwapchain() && !vkCtx.surfaceExtentZero") == 2,
          "a window with no extent must not fail the start or a mode change")

    upload = function_body(executor, "bool VK_Exec_UploadTriGeometry(") if "bool VK_Exec_UploadTriGeometry(" in executor else executor
    check("indexBytes > static_cast<size_t>( vkExec.indexRings[ slot ].capacity )" not in upload,
          "an index list larger than the ring must still reach its resident copy")

    depth = function_body(executor, "bool VK_Exec_DrawWorldDepth(")
    check("Min( fbWidth, vpX + vpW )" in depth and "clearX1 > clearX0 && clearY1 > clearY0" in depth,
          "the world-depth clear must be clamped to the render area")

    shadow = read("src/renderer/Vulkan/vk_ShadowMap.cpp")
    size_value = function_body(shadow, "static int VK_ShadowMap_AtlasSizeValue( void ) {")
    check("vkShadow.atlasFailedGeneration == tr.videoRestartCount" in size_value and "wantedSize / 2" in size_value,
          "a depth atlas size that failed must be halved, not asked for again")
    ensure = function_body(shadow, "static bool VK_ShadowMap_EnsureResources( void )")
    check("VK_ShadowMap_AtlasCreationGaveUp( wantedSize )" in ensure and "vkShadow.atlasFailedSize = wantedSize;" in ensure,
          "a failed depth atlas must be remembered")
    # the halving sequence, as VK_ShadowMap_AtlasSizeValue runs it
    minimum = int(re.search(r"VK_SHADOW_ATLAS_MIN_SIZE = (\d+);", shadow).group(1))

    def atlas_size(wanted: int, failed: int) -> int:
        while failed > 0 and wanted >= failed and wanted > minimum:
            wanted = max(minimum, wanted // 2)
        return wanted

    check([atlas_size(16384, f) for f in (0, 16384, 8192, 4096, 2048)] == [16384, 8192, 4096, 2048, 2048],
          "the atlas fallback must step 16384, 8192, 4096, 2048")

    image = read("src/renderer/Vulkan/vk_Image.cpp")
    sampler = function_body(image, "static VkSampler VK_Image_GetSampler(")
    check("return vkSamplers[ best ];" in sampler and "return vkSamplers[ 0 ];" not in sampler,
          "a full sampler cache must answer with the nearest sampler")
    check(int(re.search(r"VK_MAX_SAMPLERS = (\d+);", image).group(1)) >= 1024, "the sampler cache must hold a session's settings")

    post = read("src/renderer/Vulkan/vk_PostProcess.cpp")
    check('va( "_vkVolumetric' not in post, "the volumetric targets must not be named through va()")

    begin_main = function_body(executor, "bool VK_Exec_BeginMainRendering( bool clearColorDepth ) {")
    check("++vkExec.mainScopeGeneration;" in begin_main,
          "restarting the main rendering scope must bump mainScopeGeneration")
    restore_surf = function_body(executor, "static void VK_Exec_RestoreSurfaceState(")
    check("bindCache->Reset( vkExec.mainScopeGeneration );" in restore_surf,
          "restoring surface state after a scope break must reset the ambient bind cache")
    ambient = function_body(executor, "static void VK_Exec_DrawAmbientStages(")
    check("bindCache->SyncScope( vkExec.mainScopeGeneration );" in ambient,
          "ambient stage drawing must sync its bind cache to mainScopeGeneration")
    # preparing the PBR environment draw can reopen the scope on the 2D baseline
    pbr_env_pos = ambient.find("VK_PBR_DrawEnvironment(")
    pbr_env = ambient[pbr_env_pos:pbr_env_pos + 300] if pbr_env_pos >= 0 else ""
    pbr_reopened = pbr_env.find("if ( vkExec.mainScopeGeneration != scopeBeforePBR )")
    check("const uint64 scopeBeforePBR = vkExec.mainScopeGeneration;" in ambient[:max(pbr_env_pos, 0)]
          and 0 <= pbr_reopened < pbr_env.find("VK_Exec_RestoreSurfaceState( cmd, viewDef, drawSurf, shader, worldDepthState, bindCache );"),
          "a scope the PBR environment draw reopens must give the classic stages their surface state back")
    pbr_trans_pos = ambient.find("VK_PBR_DrawTransparentStage(")
    check(pbr_trans_pos >= 0 and "bindCache->Reset( vkExec.mainScopeGeneration );" in ambient[pbr_trans_pos:pbr_trans_pos + 260],
          "VK_PBR_DrawTransparentStage must reset the ambient bind cache")
    soft_depth_pos = ambient.find("if ( softParticle && !backEnd.currentDepthCopied )")
    check(soft_depth_pos >= 0 and "VK_Exec_RestoreSurfaceState( cmd, viewDef, drawSurf, shader, worldDepthState, bindCache );" in ambient[soft_depth_pos:soft_depth_pos + 360],
          "soft-particle depth capture must restore surface state and reset the ambient bind cache")
    vol_comp_pos = executor.find("if ( VK_PostProcess_CompositeVolumetrics( viewDef ) )")
    check(vol_comp_pos >= 0 and "backEnd.currentDepthCopied = false;" not in executor[vol_comp_pos:vol_comp_pos + 400],
          "volumetric composite writes colour only and must not invalidate _currentDepth")
    # a levelshot depth readback that cannot resume leaves the frame closed
    draw3d = code_only(function_body(executor, "void VK_GuiExecutor_Draw3DView( const viewDef_t *viewDef ) {"))
    capture_pos = draw3d.find("VK_Exec_CaptureLevelshotDepth( viewDef );")
    after_capture = draw3d[capture_pos:] if capture_pos >= 0 else ""
    unguarded = after_capture
    while "if ( vkExec.frameOpen ) {" in unguarded:
        guarded = "if ( vkExec.frameOpen ) {" + function_body(unguarded, "if ( vkExec.frameOpen ) {")
        unguarded = unguarded.replace(guarded, "", 1)
    check(capture_pos >= 0 and re.search(r"\bvkCmd\w+\(", unguarded) is None
          and "temporalLabel( vkExec.frameOpen ? vkExec.cmd : VK_NULL_HANDLE," in flat(after_capture),
          "after the levelshot depth readback, Draw3DView must record only into an open frame")
    stop_warmup = function_body(executor, "void VK_GuiExecutor_StopAsyncPipelineWarmup( bool mergeBeforeStop ) {")
    cancel_warmup = stop_warmup.find("vkAsyncPipelineWarmup.cancel.store( true, std::memory_order_release );")
    check(0 <= cancel_warmup < stop_warmup.find("vkAsyncPipelineWarmup.worker.join();")
          and "mergeBeforeStop" not in code_only(stop_warmup[:cancel_warmup]),
          "stopping the pipeline warmup must cancel the worker before joining it, merging or not")
    # the default depth target can be read back only when its format offers TRANSFER_SRC
    copy_render = function_body(executor, "bool VK_Exec_CopyRender( idImage *image, int x, int y, int width, int height,")
    check("( sourceEntry == NULL && copyDepth && !vkCtx.depthTransferSrc )" in copy_render,
          "a depth copy from the default target must need a transfer-source depth format")
    stencil_readback = function_body(executor, "bool VK_Exec_QueueStencilReadback( int mode, const char **failure )")
    check("( depthEntry == NULL && !vkCtx.depthTransferSrc )" in stencil_readback,
          "a stencil readback from the default target must need a transfer-source depth format")
    levelshot_depth = function_body(executor, "static void VK_Exec_CaptureLevelshotDepth( const viewDef_t *viewDef ) {")
    check("( sourceEntry == NULL && !vkCtx.depthTransferSrc )" in levelshot_depth,
          "the levelshot depth readback from the default target must need a transfer-source depth format")
    check(executor.count("VK_Exec_NoteCinematicUpload( pStage->texture.cinematic, cin.frameSerial );") == 1
          and "VK_Exec_CinematicResident( pStage->texture.cinematic, cin.frameSerial )" in executor,
          "the executor's cinematic stages must go through the shared residency record")
    ray_tracing = read("src/renderer/Vulkan/vk_RayTracing.cpp")
    check("if ( !VK_Exec_CinematicResident( st->texture.cinematic, cin.frameSerial ) ) {" in ray_tracing
          and "VK_Exec_NoteCinematicUpload( st->texture.cinematic, cin.frameSerial );" in ray_tracing,
          "the ray-tracing cinematic pre-pass must record its upload in the executor's residency record")

    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    fog = function_body(interactions, "static void VK_FogPass(")
    check(fog.find("GetNumStages() < 1") != -1 and fog.find("GetNumStages() < 1") < fog.find("= lightShader->GetStage( 0 );"),
          "the Vulkan fog pass must not read the stage of a material that has none")


def opengl() -> None:
    init = read("src/renderer/RenderSystem_init.cpp")
    restart = function_body(init, "static void R_ShutdownDeviceForRestart( void )")
    check("tr.CancelSavePreview();" in restart and "tr.EndVideoCapture();" in restart
          and restart.find("tr.EndVideoCapture();") < restart.find("GLimp_Shutdown();"),
          "a device restart must release the capture buffers while their device is current")

    manager = read("src/renderer/ImageManager.cpp")
    check("image->scratchRequestedSamples == imgOpts->numMSAASamples" in manager
          and "!( image->GetOpts() == wanted )" in manager
          and manager.count("scratchRequestedSamples = imgOpts->numMSAASamples;") == 2,
          "a scratch image must remember the sample count it was asked for")
    check("scratchRequestedSamples = -1;" in read("src/renderer/Image.h"), "a new image has no scratch request")

    common = read("src/renderer/draw_common.cpp")
    levels = int(re.search(r"RB_HDR_EXPOSURE_MAX_LEVELS = (\d+);", common).group(1))
    for width, height in ((1280, 720), (4096, 2160), (5120, 1440), (7680, 4320), (16384, 16384), (16384, 1)):
        w, h, count = max(1, (width + 1) // 2), max(1, (height + 1) // 2), 0
        while count < levels:
            count += 1
            if w == 1 and h == 1:
                break
            w, h = max(1, (w + 1) // 2), max(1, (h + 1) // 2)
        check(w == 1 and h == 1, f"the exposure pyramid of {width}x{height} stops at {w}x{h} after {levels} levels")

    ensure = function_body(common, "static bool RB_EnsureColorMappingProgram( void )")
    check("rbColorMappingFailedGeneration == tr.glContextGeneration" in ensure
          and "rbColorMappingFailedGeneration = tr.glContextGeneration;" in ensure
          and "rbColorMappingFailedGeneration = -1;" in ensure,
          "a colour-mapping program that failed must not be rebuilt in the same context")

    check("rbSoftParticleStage.glslProgramShareable = true;" in function_body(common, "static void RB_InitSoftParticleStage( void )"),
          "the soft-particle program must carry the uniform record")
    soft = function_body(common, "static bool RB_TryDrawSoftParticleStage(")
    check("glUniform" not in soft and soft.count("RB_GLSLStageUniform( &rbSoftParticleStage") == 7
          and soft.count("RB_GLSLStageSampler( &rbSoftParticleStage") == 2,
          "every soft-particle uniform must be written through the record")

    fog = function_body(common, "static void RB_FogPass(") if "static void RB_FogPass(" in common else common
    check("if ( lightShader->GetNumStages() < 1 ) {" in fog, "the fog pass must not read the stage of a material that has none")


def front_end() -> None:
    portals = read("src/renderer/RenderWorld_portals.cpp")
    fogged = function_body(portals, "bool idRenderWorldLocal::PortalIsFoggedOut(")
    check(fogged.find("GetNumStages() < 1") != -1 and fogged.find("GetNumStages() < 1") < fogged.find("= lightShader->GetStage(0);"),
          "the portal fog test must not read the stage of a material that has none")

    header = read("src/renderer/Model_md3.h")
    record = header[header.rfind("typedef struct", 0, header.find("} md3Shader_t;")) : header.find("} md3Shader_t;")]
    check("idMaterial" not in record and "int" in record, "md3Shader_t must be the 68-byte file record")
    md3 = read("src/renderer/Model_md3.cpp")
    check("static_assert( sizeof( md3Shader_t ) == MAX_MD3PATH + sizeof( int )" in md3, "the MD3 shader record size must be asserted")
    check("md3 = NULL;" in function_body(md3, "idRenderModelMD3::idRenderModelMD3()"), "an MD3 model must be constructed empty")
    load = function_body(md3, "void idRenderModelMD3::InitFromFile( const char *fileName )")
    check(load.count("MakeDefaultModel();") >= 4, "every failed MD3 load must leave the default model")
    check("shader->shader" not in md3, "the MD3 loader must not write into the file's shader table")
    instance = function_body(md3, "idRenderModel *idRenderModelMD3::InstantiateDynamicModel(")
    check("idMath::ClampInt( 0, surface->numFrames - 1, frame )" in instance
          and "idMath::ClampInt( 0, surface->numFrames - 1, oldframe )" in instance and "if ( md3 == NULL )" in instance,
          "MD3 frames must stay inside the surface's frames")

    world = read("src/renderer/RenderWorld_load.cpp")
    init = function_body(world, "bool idRenderWorldLocal::InitFromMap( const char *name )")
    pending = init.find("mapTimeStamp = FILE_NOT_FOUND_TIMESTAMP;")
    header_check = init.find("token.Icmp( PROC_FILE_ID )")
    parsed = init.find("mapTimeStamp = procTimeStamp;")
    bad_token = init.find('bad token')
    check(0 <= pending < header_check < bad_token < parsed, "the world takes its timestamp only after the whole file parsed")
    check(init.count("mapTimeStamp = procTimeStamp;") == 1, "the .proc timestamp is assigned in one place")
    shadow = function_body(world, "idRenderModel *idRenderWorldLocal::ParseShadowModel(")
    check("(unsigned int)tri->indexes[j] >= (unsigned int)tri->numVerts" in shadow, "prelight shadow indexes must be range checked")
    finalize = function_body(world, "static void R_RenderWorld_FinalizeLoadedWorld( idRenderWorldLocal &world )")
    check("world.numInterAreaPortals > 0 && world.areaNodes == NULL" in finalize, "portals without area nodes must be refused")

    model = read("src/renderer/Model.cpp")
    ase = function_body(model, "bool idRenderModelStatic::ConvertASEToModelSurfaces(")
    check("object->materialRef >= ase->materials.Num()" in ase and "object->materialRef = 0;" in ase,
          "an ASE material reference must be inside the material list")
    check(len(re.findall(r"material = ase->materials\[object->materialRef\];\n\s*im1 = declManager->FindMaterial", ase)) == 2
          and "im1 = tr.defaultMaterial;" in ase, "an ASE with no material list must not read one")
    for loader in ("LoadASE", "LoadLWO", "LoadMA"):
        body = function_body(model, f"bool idRenderModelStatic::{loader}( const char *fileName )")
        check("return R_ConvertedModelIsUsable( *this, converted );" in body, f"{loader} must not ignore its converter")

    md5 = read("src/renderer/Model_md5.cpp")
    joint = function_body(md5, "void idRenderModelMD5::ParseJoint(")
    check("if ( num >= jointIndex )" in joint and "num >= joints.Num() - 1" not in joint, "an MD5 joint's parent must come before it")

    render_world = read("src/renderer/RenderWorld.cpp")
    scene = function_body(render_world, "void idRenderWorldLocal::RenderScene(")
    refused = scene.find("tr.guiRecursionLevel > 0 && ( renderFlags & RF_INDEPENDENT_VIEW ) == 0")
    check(0 <= refused < scene.find("tr.guiModel->EmitFullScreen();") and refused < scene.find("tr.primaryView = parms;"),
          "a scene asked for while a GUI is drawn onto a world surface must be refused before it touches the view in progress")
    # Only the areaNodes guard may come before the walk: any other return or
    # condition there, however spelled, can drop R_CreateEntityRefs' (NULL, 0)
    # oriented-box call.
    push_polytope = code_only(function_body(render_world, "void idRenderWorldLocal::PushPolytopeIntoTree("))
    walk = push_polytope.find("PushPolytopeIntoTree_r(")
    before_walk = re.sub(
        r"if\s*\(\s*(?:areaNodes\s*==\s*(?:NULL|nullptr)|!\s*areaNodes)\s*\)\s*(?:\{\s*return\s*;\s*\}|return\s*;)",
        "", push_polytope[:walk], count=1) if walk >= 0 else "return"
    check(walk >= 0 and re.search(r"\b(?:return|if|goto|while|for|switch)\b", before_walk) is None,
          "PushPolytopeIntoTree must allow (NULL, 0) for R_CreateEntityRefs' oriented-box entity walk")

    light = read("src/renderer/tr_light.cpp")
    check("model->SetViewEntity( def->viewCount == tr.viewCount ? def->viewEntity : NULL );" in light,
          "a view entity of another view must not reach the model")

    scratch = {
        "src/renderer/tr_light.cpp": 3,
        "src/renderer/tr_turboshadow.cpp": 2,
        "src/renderer/tr_deform.cpp": 9,
        "src/renderer/ModelOverlay.cpp": 4,
        "src/renderer/Model_md5.cpp": 1,
        "src/renderer/draw_arb2.cpp": 1,
        "src/rendergeo/RenderGeometryTriSurf.cpp": 2,
    }
    for relative, expected in scratch.items():
        found = read(relative).count("OPENQ4_ALLOC16_SCRATCH(")
        check(found >= expected, f"{relative}: {found} of {expected} geometry-sized scratch buffers use the stack-or-heap macro")
    # The materialised packed-mesh copies are read after the block that fills them ends. The stack-or-heap
    # macro frees its heap copy when its own block ends, so the buffers and the triangle view that points
    # into them must be declared outside the materialising block, and the buffers at least as wide as the
    # view (2 December 2026 hoisted them, with the decal's view, out of that block).
    for relative in ("src/renderer/tr_deform.cpp", "src/renderer/ModelOverlay.cpp", "src/renderer/ModelDecal.cpp"):
        code = code_only(read(relative))
        calls = list(re.finditer(r"\bR_Materialize\w*Triangles\(\s*[^,]+,\s*&?\s*(\w+)\s*,\s*tempVerts\s*,\s*tempIndexes\s*\)", code))
        buffers = list(re.finditer(r"OPENQ4_ALLOC16_SCRATCH\(\s*(?:idDrawVert\s*,\s*tempVerts|glIndex_t\s*,\s*tempIndexes)\s*,", code))
        check(len(calls) > 0 and len(buffers) == 2 * len(calls),
              f"{relative}: every packed-mesh materialisation writes into its own scratch buffers ({len(calls)} calls, {len(buffers)} buffers)")
        for call in calls:
            owned = [b for b in buffers if b.start() < call.start() and (not [c for c in calls if b.start() < c.start() < call.start()])]
            view = [m for m in re.finditer(r"\bsrfTriangles_t\s+" + call.group(1) + r"\s*;", code) if m.start() < call.start()]
            line = code.count("\n", 0, call.start()) + 1
            check(len(owned) == 2 and view, f"{relative}:{line}: the materialised buffers and view are declared before they are filled")
            if len(owned) == 2 and view:
                filled = brace_depth(code, call.start())
                declared = brace_depth(code, view[-1].start())
                check(all(brace_depth(code, b.start()) < filled for b in owned) and declared < filled,
                      f"{relative}:{line}: a buffer that outlives its block must not be scoped inside it")
                check(all(brace_depth(code, b.start()) <= declared for b in owned),
                      f"{relative}:{line}: the materialised buffers must live as long as the view that points into them")


def main() -> int:
    for group in (vulkan, opengl, front_end):
        try:
            group()
        except (AssertionError, AttributeError) as error:
            FAILURES.append(f"{group.__name__}: {error}")
    for failure in FAILURES:
        print("FAIL:", failure)
    if FAILURES:
        return 1
    print("renderer hardening contract: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
