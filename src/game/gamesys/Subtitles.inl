// Shared SP/MP presentation; Quake 4 SDK EULA, see src/game/LICENSE.

void idPlayerView::ResetSubtitles() {
	if (subtitleGui) uiManager->DeAlloc(subtitleGui);
	subtitleGui = NULL;
	for (int i = 0; i < 2; ++i) {
		subtitleCacheText[i].Clear();
		subtitlePages[i].clear();
		subtitleRawCue[i].Clear();
		subtitleFormattedCue[i].Clear();
		subtitleLastLine[i].Clear();
		subtitleLastSpeaker[i].Clear();
		subtitleLastIndent[i] = -1.0f;
	}
	subtitleFontLang.Clear();
	subtitleFontName.Clear();
	subtitleLastAboveLine.Clear();
	subtitleLastAboveSpeaker.Clear();
	subtitleLastAboveIndent = -1.0f;
	subtitleStateValid = false;
}

void idPlayerView::DrawSubtitles() {
	static const idCVarSystem* cachedCVarSys = NULL;
	static idCVar* cvSubtitles = NULL;
	static idCVar* cvRetainedTextScale = NULL;
	static idCVar* cvSubtitleScale = NULL;
	static idCVar* cvSubtitleBackground = NULL;
	static idCVar* cvSubtitleSpeakers = NULL;
	static idCVar* cvSysLang = NULL;
	if (cachedCVarSys != cvarSystem && cvarSystem != NULL) {
		cachedCVarSys = cvarSystem;
		cvSubtitles = cvarSystem->Find("ui_subtitles");
		cvRetainedTextScale = cvarSystem->Find("ui_retainedTextScale");
		cvSubtitleScale = cvarSystem->Find("ui_subtitleScale");
		cvSubtitleBackground = cvarSystem->Find("ui_subtitleBackground");
		cvSubtitleSpeakers = cvarSystem->Find("ui_subtitleSpeakers");
		cvSysLang = cvarSystem->Find("sys_lang");
	}
	if (!player || !(cvSubtitles ? cvSubtitles->GetBool() : cvarSystem->GetCVarBool("ui_subtitles"))) return;
	idSoundWorld* world = soundSystem->GetSoundWorldFromId(SOUNDWORLD_GAME);
	if (!world) return;
	soundSubtitle_t cues[2];
	const int count = world->GetSubtitles(cues, 2);
	if (!count) return;
	if (!subtitleGui) {
		subtitleGui = uiManager->FindGui("guis/hud/subtitles.rui", true, true);
		subtitleStateValid = false;
	}
	if (!subtitleGui) return;
	const float textScale = idMath::ClampFloat(0.75f, 2.0f, cvRetainedTextScale ? cvRetainedTextScale->GetFloat() : cvarSystem->GetCVarFloat("ui_retainedTextScale"));
	const float size = 17.0f * idMath::ClampFloat(1.0f, 2.0f, cvSubtitleScale ? cvSubtitleScale->GetFloat() : cvarSystem->GetCVarFloat("ui_subtitleScale"));
	const float background = idMath::ClampFloat(0, 1, cvSubtitleBackground ? cvSubtitleBackground->GetFloat() : cvarSystem->GetCVarFloat("ui_subtitleBackground"));
	const bool showSpeakers = cvSubtitleSpeakers ? cvSubtitleSpeakers->GetBool() : cvarSystem->GetCVarBool("ui_subtitleSpeakers");
	const int screenW = renderSystem->GetScreenWidth();
	const int screenH = Max(1, renderSystem->GetScreenHeight());
	// Match the document's 720-high canvas without a minimum width, including
	// a portrait display and the headset's common virtual HUD surface.
	const float canvasW = 720.0f * screenW / screenH;
	const float width = Min(1040.0f, canvasW * 0.84f);
	const float x = (canvasW - width) * 0.5f;
	const float pitch = size * textScale * 1.4f;
	const float aspect = static_cast<float>(screenW) / screenH;
	const bool cinematic = gameLocal.GetCamera() || player->GetPrivateCameraView();
	// Where one line fits under a portrait cinematic's artwork, a lone caption pages a
	// line at a time to stay clear of the title text drawn in the picture, and with two
	// speakers the newer one takes the matching line above the artwork.
	const bool oneLineBelow = cinematic && OpenQ4Subtitles::LinesBelowArtwork(aspect, pitch) == 1;
	const int singleRows = oneLineBelow ? 1 : 2;
	const bool split = oneLineBelow && count == 2;
	const char* lang = cvSysLang ? cvSysLang->GetString() : cvarSystem->GetCVarString("sys_lang");
	if (subtitleFontName.IsEmpty() || subtitleFontLang.Cmp(lang) != 0) {
		subtitleFontLang = lang;
		renderFontMetrics_t metrics;
		subtitleFontName = va("fonts/%s/lowpixel", lang);
		if (!renderSystem->GetRetainedFontMetrics(subtitleFontName.c_str(), 48, metrics)) {
			subtitleFontName = "fonts/english/lowpixel";
		}
	}
	const idStr& fontName = subtitleFontName;
	idStr outLine[2];
	idStr outSpeaker[2];
	float outIndent[2] = { 0.0f, 0.0f };
	idStr outAboveLine;
	idStr outAboveSpeaker;
	float outAboveIndent = 0.0f;
	int outAboveLines = 0;
	int visibleLines = 1;
	for (int i = 0; i < count; ++i) {
		const soundSubtitle_t& cue = cues[i];
		// Speech the installed game (and any caption pack) has no transcript for is
		// marked rather than left blank, so missing coverage stays visible.
		const bool marker = cue.text == NULL;
		const char* text = NULL;
		if (marker) {
			text = common->GetLocalizedString("#str_231314");
		} else {
			// The line's facial-animation cues read as stage directions: "(Furrow) Okay."
			if (subtitleRawCue[i].Cmp(cue.text) != 0) {
				subtitleRawCue[i] = cue.text;
				const std::string spoken = OpenQ4Subtitles::FormatCues(cue.text);
				subtitleFormattedCue[i] = spoken.c_str();
			}
			text = subtitleFormattedCue[i].c_str();
		}
		idStr speaker;
		if (showSpeakers) {
			const int entity = cue.speakerId - 1;
			idEntity* source = entity >= 0 && entity < MAX_GENTITIES ? gameLocal.entities[entity] : NULL;
			if (source && source->GetSoundEmitter() == cue.emitterIndex) {
				// Characters speak through their head, which carries no name of its
				// own: the name belongs to the body the head is attached to.
				if (source->IsType(idAFAttachment::GetClassType()) && static_cast<idAFAttachment*>(source)->GetBody())
					source = static_cast<idAFAttachment*>(source)->GetBody();
				const char* key = source->spawnArgs.GetString("npc_name");
				const char* name = !idStr::Cmpn(key, "#str_", 5) ? common->GetLanguageDict()->FindString(key) : key;
				if (name) speaker = name;
			}
			if (speaker.IsEmpty() && cue.radio) speaker = common->GetLocalizedString("#str_231312");
		}
		auto measure = [&](const char* p, int available, float& advance) {
			unsigned int scalar = 0;
			int bytes = LangDict_NextCodePoint(p, available, scalar);
			renderFontGlyph_t glyph;
			advance = renderSystem->GetRetainedFontGlyph(fontName.c_str(), 48, scalar, glyph) ? glyph.advance * size * textScale / 48.0f : size * textScale;
			return bytes;
		};
		float speakerWidth = 0;
		if (!speaker.IsEmpty()) {
			speaker.RemoveColors(); speaker += ": ";
			for (int p = 0; p < speaker.Length();) { float advance; p += Max(1, measure(speaker.c_str() + p, speaker.Length() - p, advance)); speakerWidth += advance; }
			speakerWidth = OpenQ4Subtitles::SpeakerIndent(speakerWidth + 4, width);
			if (speakerWidth <= 0) speaker.Clear();
		}
		float available = Max(16.0f, width - 24 - speakerWidth);
		const int rows = count == 1 ? singleRows : 1;
		// A marker only says that someone speaks, so it never pages with the line. One
		// that does not fit its rows takes its short form, keeping the speaker, then
		// gives up the speaker label.
		if (marker) {
			const auto fits = [&](const char* candidate, float room) {
				return OpenQ4Subtitles::Paginate(candidate, room, rows, measure).size() <= 1;
			};
			const char* shortForm = common->GetLocalizedString("#str_231315");
			const float whole = Max(16.0f, width - 24);
			if (!fits(text, available)) {
				if (fits(shortForm, available)) text = shortForm;
				else {
					speaker.Clear(); speakerWidth = 0; available = whole;
					if (!fits(text, available)) text = shortForm;
				}
			}
		}
		idStr cacheKey(text); cacheKey += fontName;
		if (subtitleCacheText[i] != cacheKey || subtitleCacheWidth[i] != available || subtitleCacheSize[i] != size * textScale || subtitleCacheRows[i] != rows) {
			subtitleCacheText[i] = cacheKey;
			subtitlePages[i] = OpenQ4Subtitles::Paginate(text, available, rows, measure);
			subtitleCacheWidth[i] = available; subtitleCacheSize[i] = size * textScale; subtitleCacheRows[i] = rows;
		}
		const int page = marker ? (subtitlePages[i].empty() ? -1 : 0) : OpenQ4Subtitles::PageAt(subtitlePages[i], cue.timeMsec, cue.durationMsec);
		if (page < 0) continue;
		const auto& shown = subtitlePages[i][page];
		if (split && i == 0) {
			outAboveSpeaker = speaker;
			outAboveIndent = speakerWidth;
			outAboveLine = shown.lines[0].c_str();
			outAboveLines = 1;
			continue;
		}
		const int row = split ? 0 : i;
		outSpeaker[row] = speaker;
		outIndent[row] = speakerWidth;
		outLine[row] = shown.lines[0].c_str();
		visibleLines = Max(visibleLines, row + 1);
		if (count == 1 && !shown.lines[1].empty()) {
			outLine[1] = shown.lines[1].c_str();
			outIndent[1] = speakerWidth;
			visibleLines = 2;
		}
	}
	const float bottom = OpenQ4Subtitles::CanvasBottom(aspect, cinematic, pitch, visibleLines);
	const float aboveBottom = OpenQ4Subtitles::CanvasAboveBottom(aspect);
	const bool stateChanged = !subtitleStateValid ||
		subtitleLastWidth != width || subtitleLastX != x || subtitleLastSize != size ||
		subtitleLastPitch != pitch || subtitleLastBackground != background ||
		subtitleLastBottom != bottom || subtitleLastAboveBottom != aboveBottom ||
		subtitleLastVisibleLines != visibleLines || subtitleLastAboveLines != outAboveLines ||
		subtitleLastIndent[0] != outIndent[0] || subtitleLastIndent[1] != outIndent[1] ||
		subtitleLastAboveIndent != outAboveIndent ||
		subtitleLastLine[0].Cmp(outLine[0]) != 0 || subtitleLastLine[1].Cmp(outLine[1]) != 0 ||
		subtitleLastSpeaker[0].Cmp(outSpeaker[0]) != 0 || subtitleLastSpeaker[1].Cmp(outSpeaker[1]) != 0 ||
		subtitleLastAboveLine.Cmp(outAboveLine) != 0 || subtitleLastAboveSpeaker.Cmp(outAboveSpeaker) != 0;
	if (stateChanged) {
		subtitleGui->SetStateFloat("width", width);
		subtitleGui->SetStateFloat("x", x);
		subtitleGui->SetStateFloat("size", size);
		subtitleGui->SetStateFloat("pitch", pitch);
		subtitleGui->SetStateFloat("background", background);
		for (int line = 0; line < 2; ++line) {
			subtitleGui->SetStateString(va("line%d", line), outLine[line].c_str());
			subtitleGui->SetStateString(va("speaker%d", line), outSpeaker[line].c_str());
			subtitleGui->SetStateFloat(va("indent%d", line), outIndent[line]);
			subtitleLastLine[line] = outLine[line];
			subtitleLastSpeaker[line] = outSpeaker[line];
			subtitleLastIndent[line] = outIndent[line];
		}
		subtitleGui->SetStateString("aboveLine", outAboveLine.c_str());
		subtitleGui->SetStateString("aboveSpeaker", outAboveSpeaker.c_str());
		subtitleGui->SetStateFloat("aboveIndent", outAboveIndent);
		subtitleGui->SetStateFloat("aboveLines", static_cast<float>(outAboveLines));
		subtitleGui->SetStateFloat("lines", static_cast<float>(visibleLines));
		// Placed once the line count is known: below a portrait cinematic's artwork it hangs from its top.
		subtitleGui->SetStateFloat("bottom", bottom);
		subtitleGui->SetStateFloat("aboveBottom", aboveBottom);
		subtitleGui->StateChanged(gameLocal.time);
		subtitleLastWidth = width;
		subtitleLastX = x;
		subtitleLastSize = size;
		subtitleLastPitch = pitch;
		subtitleLastBackground = background;
		subtitleLastBottom = bottom;
		subtitleLastAboveBottom = aboveBottom;
		subtitleLastVisibleLines = visibleLines;
		subtitleLastAboveLines = outAboveLines;
		subtitleLastAboveLine = outAboveLine;
		subtitleLastAboveSpeaker = outAboveSpeaker;
		subtitleLastAboveIndent = outAboveIndent;
		subtitleStateValid = true;
	}
	const bool previous = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D(true);
	subtitleGui->Redraw(gameLocal.time);
	renderSystem->SetUseUIViewportFor2D(previous);
}
