// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "../Game_local.h"
#include "GameState.h"
#include "GameTypes.h"
#include "CTF.h"
#include "Horde.h"
#include "ObjectiveMarkerLayout.h"
#include "../gamesys/HudPrimitives.h"

idCVar hud_objectiveMarkers("hud_objectiveMarkers", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"show multiplayer objective locations, status and distance");

namespace {
constexpr int MaxVisible = 8;
constexpr int MaxObjectives = 64;
enum Kind { Base, Zone, Assault };
struct Marker {
	idEntity* entity = nullptr;
	Kind kind = Base;
	int team = TEAM_NONE;
	idVec3 origin;
	float distance = 0;
	objectiveMarker::Placement position;
};

bool IsZone(idEntity* entity) {
	const int zone = entity->spawnArgs.GetInt("controlZone");
	return zone >= 1 && zone <= 3 && entity->IsType(idTrigger_Multi::GetClassType());
}

// The existing DeadZone protocol publishes each authored entityAffect's shader
// state. Never assign the aggregate HUD's last owner to every zone on a custom
// multi-zone map. Without a per-zone visual target, only a single-zone map can
// safely use that aggregate state. Unknown remains a location-only marker.
int ZoneOwner(idEntity* zone, int zoneCount) {
	rvGameState* state = gameLocal.mpGame.GetGameState();
	if (!state || !state->IsType(riDZGameState::GetClassType())) return -1;
	auto* dz = static_cast<riDZGameState*>(state);
	idEntity* target = gameLocal.FindEntity(zone->spawnArgs.GetString("entityAffect"));
	if (target) {
		const float value = target->GetRenderEntity()->shaderParms[7];
		for (int owner=0;owner<=3;++owner) if (value == float(owner)) return owner;
	}
	if (zoneCount != 1) return -1;
	const dzState_t marine = dz->GetDZState(TEAM_MARINE), strogg = dz->GetDZState(TEAM_STROGG);
	if (marine == DZ_DEADLOCK || strogg == DZ_DEADLOCK) return 3;
	if (marine == DZ_TAKEN) return TEAM_MARINE;
	if (strogg == DZ_TAKEN) return TEAM_STROGG;
	return 2;
}

// Native triangles and strokes are fed through the retained HUD's vector
// backend, with the same geometry as the stock fallback. xScale compensates
// the engine's stretched 640x480 submission space, keeping 45-degree cuts.
class Painter {
public:
	Painter(float scaleX) : xScale(scaleX), white(declManager->FindMaterial("_white")) {}
	void Polygon(const idVec2 (&points)[4], const idVec4& color) {
		idVec2 quad[4];
		for (int i=0;i<4;++i) quad[i].Set(points[i].x*xScale,points[i].y);
		packet.Quad(quad,idVec4(0,0,1,1),color,white);
	}
	void Line(float x,float y,float endX,float endY,float width,const idVec4& color) {
		idVec2 d(endX-x,endY-y);
		if (d.Normalize() < .001f) return;
		const idVec2 n(-d.y*width*.5f,d.x*width*.5f);
		const idVec2 a(x,y),b(endX,endY);
		// Clockwise on the y-down canvas, like Rect: the stock GUI renderer
		// culls the opposite winding even though the retained backend does not.
		const idVec2 quad[4]={a-n,b-n,b+n,a+n}; Polygon(quad,color);
	}
	void Outline(const idVec2 (&points)[4],float width,const idVec4& color) {
		for (int i=0;i<4;++i) Line(points[i].x,points[i].y,points[(i+1)%4].x,points[(i+1)%4].y,width,color);
	}
	void Flag(float x,float y,float scale,flagState_t state,const idVec4& color) {
		const float top=state==FS_DROPPED?-3.f:-6.f;
		Line(x-4*scale,y+6*scale,x-4*scale,y-6*scale,1.2f*scale,color);
		const idVec2 flag[4]={idVec2(x-3*scale,y+top*scale),idVec2(x+6*scale,y+top*scale),
			idVec2(x+3*scale,y+(top+4)*scale),idVec2(x-3*scale,y+(top+4)*scale)};
		if (state==FS_AT_BASE) Polygon(flag,color);
		else Outline(flag,.9f*scale,color);
		Line(x-6*scale,y+6*scale,x+6*scale,y+6*scale,1.2f*scale,color);
		// The solid pennant is home; a hollow pennant has left the base. Its
		// small upward/downward cue distinguishes carried from dropped.
		if (state!=FS_AT_BASE) {
			const float tip=state==FS_DROPPED?5.f:1.f;
			Line(x+scale,y+3*scale,x+3*scale,y+tip*scale,scale,color);
			Line(x+3*scale,y+tip*scale,x+5*scale,y+3*scale,scale,color);
		}
	}
	void Zone(float x,float y,float scale,int owner,bool locked,const idVec4& color) {
		// Open corners stay legible over a filled or split control core.
		for (int sx=-1;sx<=1;sx+=2) for (int sy=-1;sy<=1;sy+=2) {
			Line(x+sx*5*scale,y+sy*2.5f*scale,x+sx*5*scale,y+sy*5*scale,1.2f*scale,color);
			Line(x+sx*5*scale,y+sy*5*scale,x+sx*2.5f*scale,y+sy*5*scale,1.2f*scale,color);
		}
		if (owner==3) {
			const idVec2 left[4]={idVec2(x-4*scale,y),idVec2(x-scale,y-3*scale),idVec2(x-scale,y+3*scale),idVec2(x-4*scale,y)};
			const idVec2 right[4]={idVec2(x+4*scale,y),idVec2(x+scale,y+3*scale),idVec2(x+scale,y-3*scale),idVec2(x+4*scale,y)};
			Polygon(left,idVec4(.67f,.89f,.33f,color.w)); Polygon(right,idVec4(1,.56f,0,color.w));
		} else if (owner==TEAM_MARINE || owner==TEAM_STROGG) {
			const idVec2 core[4]={idVec2(x,y-3*scale),idVec2(x+3*scale,y),idVec2(x,y+3*scale),idVec2(x-3*scale,y)};
			Polygon(core,color);
		}
		if (locked) {
			// A restrained padlock replaces the artifact-required sentence.
			const float lx=x+8*scale,ly=y+8*scale;
			const idVec2 back[4]={idVec2(lx-4*scale,ly-4*scale),idVec2(lx+4*scale,ly-4*scale),
				idVec2(lx+4*scale,ly+4*scale),idVec2(lx-4*scale,ly+4*scale)};
			Polygon(back,idVec4(0,0,0,.72f*color.w));
			const idVec4 lock(.87f,.92f,.77f,color.w);
			const idVec2 body[4]={idVec2(lx-2.5f*scale,ly),idVec2(lx+2.5f*scale,ly),
				idVec2(lx+2.5f*scale,ly+3*scale),idVec2(lx-2.5f*scale,ly+3*scale)};
			Outline(body,.9f*scale,lock);
			Line(lx-1.5f*scale,ly,lx-1.5f*scale,ly-2.5f*scale,.9f*scale,lock);
			Line(lx-1.5f*scale,ly-2.5f*scale,lx+1.5f*scale,ly-2.5f*scale,.9f*scale,lock);
			Line(lx+1.5f*scale,ly-2.5f*scale,lx+1.5f*scale,ly,.9f*scale,lock);
		}
	}
	void Text(const char* text,float x,float y,float scale,float width,const idVec4& color) {
		idList<uiHudPrimitive_t> glyphs;
		// Shape the localized distance on one line and centre its actual ink.
		uiManager->BuildHudText(text,.18f,512,15,glyphs);
		if (!glyphs.Num()) return;
		float left=512,right=0;
		for (int i=0;i<glyphs.Num();++i) for (int n=0;n<4;++n) {
			left=Min(left,glyphs[i].points[n].x); right=Max(right,glyphs[i].points[n].x);
		}
		const float fit=Min(1.f,width/Max(1.f,right-left+4));
		const float center=(left+right)*.5f;
		for (int shadow=1;shadow>=0;--shadow) for (int i=0;i<glyphs.Num();++i) {
			const auto& item=glyphs[i]; idVec2 quad[4];
			for (int n=0;n<4;++n) quad[n].Set((x+(item.points[n].x-center+shadow*.6f)*scale*fit)*xScale,
				y+(item.points[n].y+shadow*.6f)*scale*fit);
			packet.Quad(quad,item.uv,shadow?idVec4(0,0,0,color.w*.85f):color,item.material,true);
		}
	}
	void Rect(float x0,float y0,float x1,float y1,const idVec4& color) {
		if (x1<=x0 || y1<=y0) return;
		const idVec2 quad[4]={idVec2(x0,y0),idVec2(x1,y0),idVec2(x1,y1),idVec2(x0,y1)};
		Polygon(quad,color);
	}
	void ChamferBox(float x0,float y0,float x1,float y1,float cut,const idVec4& fill,const idVec4& border,float borderW) {
		const float c=Min(cut,Min((x1-x0)*.4f,(y1-y0)*.4f));
		// Fill composed of 3 quads matching a 45-degree chamfered top-right & bottom-left frame
		const idVec2 topQ[4]={idVec2(x0,y0),idVec2(x1-c,y0),idVec2(x1,y0+c),idVec2(x0,y0+c)};
		const idVec2 midQ[4]={idVec2(x0,y0+c),idVec2(x1,y0+c),idVec2(x1,y1-c),idVec2(x0,y1-c)};
		const idVec2 botQ[4]={idVec2(x0,y1-c),idVec2(x1,y1-c),idVec2(x1,y1),idVec2(x0+c,y1)};
		Polygon(topQ,fill);
		Polygon(midQ,fill);
		Polygon(botQ,fill);
		// 6-segment 45-degree chamfered outline
		Line(x0,y0,x1-c,y0,borderW,border);
		Line(x1-c,y0,x1,y0+c,borderW,border);
		Line(x1,y0+c,x1,y1,borderW,border);
		Line(x1,y1,x0+c,y1,borderW,border);
		Line(x0+c,y1,x0,y1-c,borderW,border);
		Line(x0,y1-c,x0,y0,borderW,border);
	}
	void HordeThreat(float x,float y,float scale,int kind,const idVec4& color) {
		if (kind==rvHordeGameState::HORDE_MARKER_BOSS) {
			const float inner=6.5f*scale;
			const idVec2 core[4]={idVec2(x,y-inner),idVec2(x+inner,y),idVec2(x,y+inner),idVec2(x-inner,y)};
			const idVec4 gold(1.f,.78f,.22f,color.w);
			Outline(core,1.3f*scale,gold);
			const idVec2 pip[4]={idVec2(x,y-2.5f*scale),idVec2(x+2.5f*scale,y),idVec2(x,y+2.5f*scale),idVec2(x-2.5f*scale,y)};
			Polygon(pip,color);
		} else if (kind==rvHordeGameState::HORDE_MARKER_CHAMPION) {
			const float arm=5.f*scale;
			Line(x-arm,y+1.5f*scale,x,y-3.5f*scale,1.3f*scale,color);
			Line(x,y-3.5f*scale,x+arm,y+1.5f*scale,1.3f*scale,color);
			Line(x-arm*.65f,y+4.f*scale,x,y-.2f*scale,1.1f*scale,color);
			Line(x,y-.2f*scale,x+arm*.65f,y+4.f*scale,1.1f*scale,color);
		} else {
			const float arm=4.5f*scale;
			Line(x-arm,y,x-1.8f*scale,y,1.2f*scale,color);
			Line(x+1.8f*scale,y,x+arm,y,1.2f*scale,color);
			Line(x,y-arm,x,y-1.8f*scale,1.2f*scale,color);
			Line(x,y+1.8f*scale,x,y+arm,1.2f*scale,color);
			const idVec2 pip[4]={idVec2(x,y-1.8f*scale),idVec2(x+1.8f*scale,y),idVec2(x,y+1.8f*scale),idVec2(x-1.8f*scale,y)};
			Polygon(pip,color);
		}
	}
	void Draw() { packet.Draw("native/objective-markers"); }
private:
	float xScale;
	const idMaterial* white;
	rvHudPrimitives packet;
};
}

void rvObjectiveMarkers::Clear() {
	objectives.Clear(); nextScan=0;
}

void rvObjectiveMarkers::Discover() {
	objectives.Clear();
	const bool flags=gameLocal.IsFlagGameType();
	for (idEntity* e=gameLocal.spawnedEntities.Next();e;e=e->spawnNode.Next()) {
		const bool base=flags && e->IsType(rvItemCTFFlag::GetClassType()) && !e->spawnArgs.GetBool("dropped");
		const bool zone=gameLocal.gameType==GAME_DEADZONE && IsZone(e);
		const bool assault=flags && e->IsType(rvCTF_AssaultPoint::GetClassType());
		if ((base || zone || assault) && objectives.Num()<MaxObjectives) {
			idEntityPtr<idEntity> ref; ref=e; objectives.Append(ref);
		}
	}
	nextScan=gameLocal.time+1000;
}

void rvObjectiveMarkers::Draw(idPlayer* viewer,idUserInterface* hud,const renderView_t* view) {
	idPlayer* local=gameLocal.GetLocalPlayer();
	rvGameState* state=gameLocal.mpGame.GetGameState();
	const bool isHorde=gameLocal.gameType==GAME_HORDE;
	if (!gameLocal.isMultiplayer || !hud || !viewer || !view || !state ||
		(!gameLocal.IsFlagGameType() && gameLocal.gameType!=GAME_DEADZONE && !isHorde) ||
		!g_showHud.GetBool() || viewer->disableHud || viewer->GuiActive() ||
		viewer->GetInfluenceLevel()!=INFLUENCE_NONE || gameLocal.GetCamera() ||
		viewer->scoreBoardOpen || viewer->forceScoreBoard || viewer->objectiveSystemOpen ||
		(local && (local->scoreBoardOpen || local->forceScoreBoard || (!isHorde && local->spectating && local->spectator!=viewer->entityNumber))) ||
		gameLocal.mpGame.GetCurrentMenu()!=0 || gameLocal.mpGame.ArenaCampaignPresentationActive()) return;
	if (!isHorde && (viewer->health<=0 || viewer->spectating)) return;
	const mpGameState_t phase=state->GetMPGameState();
	if (phase!=WARMUP && phase!=COUNTDOWN && phase!=GAMEON && phase!=SUDDENDEATH) return;

	if (isHorde) {
		const rvHordeGameState* horde=gameLocal.mpGame.GetHordeState();
		if (!horde) return;
		if (local && local->spectating && local->spectator!=viewer->entityNumber && local!=viewer) return;
		const bool viewerAlive=(viewer->health>0 && !viewer->spectating);
		const float width=480.f*renderSystem->GetScreenWidth()/Max(1,renderSystem->GetScreenHeight());
		const float scale=idMath::ClampFloat(.75f,1.5f,cvarSystem->GetCVarFloat("ui_hudScale"));
		const float safe=idMath::ClampFloat(0,10,cvarSystem->GetCVarFloat("ui_hudSafeInset"))*.01f;
		const float hudOpacity=idMath::ClampFloat(0,1,cvarSystem->GetCVarFloat("ui_hudOpacity"));
		const bool drawBossBar=(phase==GAMEON && horde->GetBossMaxHealth()>0 && horde->GetBossHealth()>0);
		const int wildcard=horde->GetWaveWildcard();
		const bool drawWildcard=(phase==GAMEON && wildcard>horde::WILDCARD_NONE && wildcard<horde::WILDCARD_COUNT);
		const bool drawRally=(phase==GAMEON && horde->GetRallyTarget()>0);
		const int myTier=viewerAlive ? horde->GetMomentumTier(viewer->entityNumber) : 0;
		const bool drawMomentum=(phase==GAMEON && viewerAlive && myTier>0);
		const bool drawMarkers=(phase==GAMEON && viewerAlive && hud_objectiveMarkers.GetBool() && !viewer->IsZoomed() && horde->GetMarkerCount()>0);
		if (!drawBossBar && !drawWildcard && !drawRally && !drawMomentum && !drawMarkers) return;

		Painter paint(640.f/width);
		const float cx=width*.5f;
		float topStackY=Max(58.f*scale,480.f*safe+40.f*scale);

		if (drawBossBar) {
			const int hp=horde->GetBossHealth();
			const int maxHp=Max(1,horde->GetBossMaxHealth());
			const float frac=idMath::ClampFloat(0.f,1.f,float(hp)/float(maxHp));
			// Smooth trailing damage-drain segment so heavy bursts read immediately
			static int sTrailWave=-1;
			static float sTrailFrac=1.f;
			static int sTrailHoldUntil=0;
			static int sTrailLastTime=0;
			if (sTrailWave!=horde->GetWave() || frac>sTrailFrac || gameLocal.time<sTrailLastTime) {
				sTrailWave=horde->GetWave();
				sTrailFrac=frac;
				sTrailHoldUntil=gameLocal.time;
			} else if (frac<sTrailFrac) {
				if (sTrailHoldUntil<gameLocal.time-250) {
					sTrailHoldUntil=gameLocal.time+140;
				}
				if (gameLocal.time>=sTrailHoldUntil) {
					const float dt=idMath::ClampFloat(0.f,.1f,(gameLocal.time-sTrailLastTime)*.001f);
					sTrailFrac=Max(frac,sTrailFrac-dt*.45f);
				}
			}
			sTrailLastTime=gameLocal.time;

			const float barW=210.f*scale;
			const float barH=10.f*scale;
			const float barX0=cx-barW*.5f;
			const float barY0=topStackY;
			const float cut=4.5f*scale;

			const int bossIdx=horde->GetWaveBoss();
			const char* bossName=(bossIdx>=0 && bossIdx<horde::NUM_BOSS_PROFILES)
				? common->GetLocalizedString(horde::bossProfiles[bossIdx].nameString)
				: common->GetLocalizedString("#str_41414");
			paint.Text(bossName,cx,barY0-15.f*scale,scale*1.05f,barW,idVec4(.97f,.92f,.82f,hudOpacity));

			const float lowPulse=(frac<.25f) ? (.76f+.24f*sinf(gameLocal.time*.012f)) : 1.f;
			const idVec4 frameFill(.04f,.04f,.04f,.78f*hudOpacity);
			const idVec4 frameBorder(1.f,.34f*lowPulse,.14f*lowPulse,.94f*hudOpacity);
			paint.ChamferBox(barX0-2.f*scale,barY0-2.f*scale,barX0+barW+2.f*scale,barY0+barH+2.f*scale,cut,frameFill,frameBorder,1.15f*scale);

			const float trailW=barW*sTrailFrac;
			const float fillW=barW*frac;
			if (trailW>fillW+.8f) {
				paint.Rect(barX0+fillW,barY0,barX0+trailW,barY0+barH,idVec4(1.f,.78f,.36f,.72f*hudOpacity));
			}
			if (fillW>1.f) {
				const idVec4 barColor(.94f,.22f,.12f,.95f*hudOpacity);
				const idVec4 highlight(1.f,.64f,.30f,.42f*hudOpacity);
				paint.Rect(barX0,barY0,barX0+fillW,barY0+barH,barColor);
				paint.Rect(barX0,barY0,barX0+fillW,barY0+barH*.34f,highlight);
			}
			const idStr hpText=va("%d / %d",hp,maxHp);
			paint.Text(hpText.c_str(),cx,barY0+barH+3.f*scale,scale*.85f,barW,idVec4(.92f,.90f,.84f,.88f*hudOpacity));
			topStackY=barY0+barH+19.f*scale;
		}

		if (drawWildcard) {
			const char* wcName=common->GetLocalizedString(horde::wildcardInfo[wildcard].banner);
			const idStr wcLabel=va(common->GetLocalizedString("#str_41462"),wcName);
			const float pillW=172.f*scale;
			const float pillH=15.f*scale;
			const float px0=cx-pillW*.5f;
			const float py0=topStackY;
			paint.ChamferBox(px0,py0,px0+pillW,py0+pillH,4.f*scale,
				idVec4(.08f,.05f,.02f,.76f*hudOpacity),idVec4(1.f,.62f,.14f,.90f*hudOpacity),1.f*scale);
			paint.Text(wcLabel.c_str(),cx,py0+2.5f*scale,scale*.84f,pillW-12.f*scale,idVec4(1.f,.88f,.58f,.95f*hudOpacity));
			topStackY=py0+pillH+5.f*scale;
		}

		if (drawRally) {
			const int rProg=horde->GetRallyProgress();
			const int rTarget=Max(1,horde->GetRallyTarget());
			const float rFrac=idMath::ClampFloat(0.f,1.f,float(rProg)/float(rTarget));
			const float rW=156.f*scale;
			const float rH=15.f*scale;
			const float rx0=cx-rW*.5f;
			const float ry0=topStackY;
			paint.ChamferBox(rx0,ry0,rx0+rW,ry0+rH,4.f*scale,
				idVec4(.02f,.06f,.06f,.76f*hudOpacity),idVec4(.28f,.88f,.66f,.88f*hudOpacity),1.f*scale);
			const float innerPad=2.f*scale;
			const float fillW=(rW-innerPad*2.f)*rFrac;
			if (fillW>1.f) {
				paint.Rect(rx0+innerPad,ry0+rH-3.5f*scale,rx0+innerPad+fillW,ry0+rH-1.5f*scale,idVec4(.32f,.96f,.68f,.90f*hudOpacity));
			}
			const idStr rallyText=va(common->GetLocalizedString("#str_41463"),va("%d",rProg),va("%d",rTarget));
			paint.Text(rallyText.c_str(),cx,ry0+1.5f*scale,scale*.80f,rW-10.f*scale,idVec4(.86f,.98f,.92f,.94f*hudOpacity));
			topStackY=ry0+rH+5.f*scale;
		}

		if (drawMomentum) {
			const int step=Max(1,horde->GetStreakStep());
			const int prog=idMath::ClampInt(0,step,horde->GetStreakProgress(viewer->entityNumber));
			const float mFrac=idMath::ClampFloat(0.f,1.f,float(prog)/float(step));
			const float mW=112.f*scale;
			const float mH=17.f*scale;
			const float mx1=width-Max(16.f*scale,width*safe);
			const float mx0=mx1-mW;
			const float my0=Max(58.f*scale,480.f*safe+38.f*scale);
			const idVec4 mBorder=(myTier>=3) ? idVec4(1.f,.78f,.18f,.94f*hudOpacity) :
				(myTier==2 ? idVec4(.34f,.88f,1.f,.92f*hudOpacity) : idVec4(.64f,.92f,.36f,.88f*hudOpacity));
			paint.ChamferBox(mx0,my0,mx1,my0+mH,4.f*scale,idVec4(.04f,.05f,.06f,.76f*hudOpacity),mBorder,1.f*scale);
			const float innerPad=2.f*scale;
			const float fillW=(mW-innerPad*2.f)*mFrac;
			if (fillW>1.f) {
				paint.Rect(mx0+innerPad,my0+mH-3.5f*scale,mx0+innerPad+fillW,my0+mH-1.5f*scale,mBorder);
			}
			const idStr momText=va(common->GetLocalizedString("#str_41464"),va("%d",myTier));
			paint.Text(momText.c_str(),mx0+mW*.5f,my0+2.f*scale,scale*.82f,mW-10.f*scale,idVec4(.96f,.95f,.86f,.95f*hudOpacity));
		}

		if (drawMarkers) {
			idVec3 projectionOrigin=view->vieworg;
			idMat3 projectionAxis=view->viewaxis;
			vrFrameState_t vrFrame; float trackingYaw;
			const bool stereo=viewer->GetVRView(vrFrame,trackingYaw) && vrFrame.stereo;
			float hudDistance=0,hudWidth=0,hudOffset=0;
			bool canProject=true;
			if (stereo) {
				if (!vrFrame.head.valid) {
					canProject=false;
				} else {
					idVec3 eyeOrigin; idMat3 eyeAxis;
					viewer->GetPresentationViewPos(eyeOrigin,eyeAxis);
					eyeOrigin.z+=viewer->VRCrouchLift(vrFrame);
					vrPose_t head=vrFrame.head;
					head.origin+=VR_HeadOffsetCorrection(vrFrame);
					VR_PoseToWorld(head,eyeOrigin,trackingYaw,projectionOrigin,projectionAxis);
					hudDistance=idMath::ClampFloat(.5f,5.f,cvarSystem->GetCVarFloat("vr_hudDistance"));
					hudWidth=idMath::ClampFloat(.3f,4.f,cvarSystem->GetCVarFloat("vr_hudWidth"));
					hudOffset=vrFrame.aimMode==VR_AIM_HAND && !cvarSystem->GetCVarBool("vr_hudOnSight") ?
						cvarSystem->GetCVarFloat("vr_hudHeightOffset") : 0;
				}
			}
			if (canProject) {
				const float marginX=Max(38.f*scale,width*safe),marginY=Max(80.f*scale,480.f*safe);
				const float tanX=tanf(DEG2RAD(view->fov_x)*.5f),tanY=tanf(DEG2RAD(view->fov_y)*.5f);
				struct HordeMarkerProj {
					int kind;
					float distance;
					objectiveMarker::Placement position;
				};
				HordeMarkerProj hmarkers[rvHordeGameState::HORDE_MAX_MARKERS];
				int drawn=0;
				const int mCount=Min(horde->GetMarkerCount(),(int)rvHordeGameState::HORDE_MAX_MARKERS);
				for (int i=0;i<mCount && drawn<MaxVisible;++i) {
					const auto& hm=horde->GetMarker(i);
					const idVec3 delta=hm.origin-projectionOrigin;
					const float dist=delta.Length();
					if (!std::isfinite(dist)) continue;
					const float right=-(delta*projectionAxis[1]),up=delta*projectionAxis[2],forward=delta*projectionAxis[0];
					objectiveMarker::Placement pos;
					const bool projected=stereo ? objectiveMarker::ProjectOnHud(right,up,forward,hudDistance,hudWidth,hudOffset,
						width,480,marginX,marginY,pos) :
						objectiveMarker::Project(right,up,forward,tanX,tanY,width,480,marginX,marginY,pos);
					if (!projected) continue;
					bool hidden=false;
					for (int j=0;j<drawn;++j) {
						const auto& p=hmarkers[j].position;
						if (objectiveMarker::Overlaps(pos.x,pos.y,18*scale,18*scale,p.x,p.y,18*scale,18*scale)) hidden=true;
					}
					if (!hidden) {
						hmarkers[drawn].kind=hm.kind;
						hmarkers[drawn].distance=dist;
						hmarkers[drawn].position=pos;
						drawn++;
					}
				}
				bool distances[MaxVisible]={};
				for (int i=0;i<drawn;++i) {
					const auto& m=hmarkers[i]; const auto& p=m.position;
					const float emphasis=m.kind==rvHordeGameState::HORDE_MARKER_BOSS ? Max(p.emphasis,.9f) : p.emphasis;
					bool details=emphasis>.65f;
					for (int j=0;j<drawn;++j) if (i!=j) {
						const auto& other=hmarkers[j].position;
						if (objectiveMarker::Overlaps(p.x,p.y+23*scale,30*scale,6*scale,other.x,other.y,18*scale,18*scale) ||
							(distances[j] && objectiveMarker::Overlaps(p.x,p.y+23*scale,30*scale,6*scale,other.x,other.y+23*scale,30*scale,6*scale)))
							details=false;
					}
					distances[i]=details;
					const float alpha=emphasis*(p.edge?.82f:1.f)*hudOpacity;
					const idVec4 color=m.kind==rvHordeGameState::HORDE_MARKER_BOSS ? idVec4(1.f,.24f,.14f,alpha) :
						(m.kind==rvHordeGameState::HORDE_MARKER_CHAMPION ? idVec4(.34f,.86f,1.f,alpha) : idVec4(1.f,.56f,0.f,alpha));
					const float x=p.x,y=p.y;
					const float r=(m.kind==rvHordeGameState::HORDE_MARKER_BOSS ? 13.f : 11.f)*scale;
					const idVec2 diamond[4]={idVec2(x,y-r-2*scale),idVec2(x+r+2*scale,y),idVec2(x,y+r+2*scale),idVec2(x-r-2*scale,y)};
					paint.Polygon(diamond,idVec4(0,0,0,.52f*alpha));
					paint.Outline(diamond,(m.kind==rvHordeGameState::HORDE_MARKER_BOSS?1.2f:.9f)*scale,idVec4(color.x,color.y,color.z,alpha*.8f));
					paint.HordeThreat(x,y,scale,m.kind,color);
					if (p.edge) {
						const idVec2 direction(p.directionX,p.directionY),normal(-p.directionY,p.directionX),center(x,y);
						const idVec2 tip=center+direction*(21*scale),tail=center+direction*(16*scale);
						paint.Line(tail.x+normal.x*3*scale,tail.y+normal.y*3*scale,tip.x,tip.y,1.4f*scale,color);
						paint.Line(tail.x-normal.x*3*scale,tail.y-normal.y*3*scale,tip.x,tip.y,1.4f*scale,color);
					}
					if (details) {
						const int metres=idMath::ClampInt(0,9999,idMath::Ftoi(m.distance*.0254f+.5f));
						const idStr distance=va(common->GetLocalizedString("#str_231325"),metres);
						paint.Text(distance.c_str(),x,y+16*scale,scale,56,idVec4(.92f,.93f,.85f,alpha*.88f));
					}
				}
			}
		}

		paint.Draw();
		return;
	}

	if (!hud_objectiveMarkers.GetBool() || viewer->IsZoomed()) return;
	// Match PlayerView's actual stereo path, including lean correction and
	// physical crouch. Inactive VR and flat spectator/camera views still use
	// their normal render view, even when vr_enable remains archived as 1.
	idVec3 projectionOrigin=view->vieworg;
	idMat3 projectionAxis=view->viewaxis;
	vrFrameState_t vrFrame; float trackingYaw;
	const bool stereo=viewer->GetVRView(vrFrame,trackingYaw) && vrFrame.stereo;
	float hudDistance=0,hudWidth=0,hudOffset=0;
	if (stereo) {
		if (!vrFrame.head.valid) return;
		idVec3 eyeOrigin; idMat3 eyeAxis;
		viewer->GetPresentationViewPos(eyeOrigin,eyeAxis);
		eyeOrigin.z+=viewer->VRCrouchLift(vrFrame);
		vrPose_t head=vrFrame.head;
		head.origin+=VR_HeadOffsetCorrection(vrFrame);
		VR_PoseToWorld(head,eyeOrigin,trackingYaw,projectionOrigin,projectionAxis);
		// Keep these dimensions aligned with OpenXRSystem::EndFrame's HUD quad.
		hudDistance=idMath::ClampFloat(.5f,5.f,cvarSystem->GetCVarFloat("vr_hudDistance"));
		hudWidth=idMath::ClampFloat(.3f,4.f,cvarSystem->GetCVarFloat("vr_hudWidth"));
		hudOffset=vrFrame.aimMode==VR_AIM_HAND && !cvarSystem->GetCVarBool("vr_hudOnSight") ?
			cvarSystem->GetCVarFloat("vr_hudHeightOffset") : 0;
	}
	if (!nextScan || gameLocal.time>=nextScan || gameLocal.time<nextScan-1000) Discover();

	Marker markers[MaxObjectives]; int count=0,zoneCount=0;
	for (int i=0;i<objectives.Num();++i) {
		idEntity* e=objectives[i].GetEntity();
		if (!e || e->GetInstance()!=viewer->GetInstance() || !e->GetPhysics()) continue;
		Marker m; m.entity=e; m.origin=e->GetPhysics()->GetOrigin();
		if (IsZone(e)) {
			if (!(e->GetPhysics()->GetContents() & CONTENTS_TRIGGER)) continue;
			m.kind=Zone; m.team=e->spawnArgs.GetInt("controlZone")-1;
			m.origin=e->GetPhysics()->GetAbsBounds().GetCenter(); ++zoneCount;
		} else if (e->IsType(rvCTF_AssaultPoint::GetClassType())) {
			m.kind=Assault;
			auto* point=static_cast<rvCTF_AssaultPoint*>(e);
			if (state->IsType(rvCTFGameState::GetClassType()) && point->GetIndex()>=0 && point->GetIndex()<MAX_AP)
				m.team=static_cast<rvCTFGameState*>(state)->GetAPOwner(point->GetIndex());
		} else {
			m.team=e->spawnArgs.GetInt("team","-1");
			if (m.team<0 || m.team>TEAM_MAX) continue;
		}
		m.distance=(m.origin-projectionOrigin).Length();
		if (!std::isfinite(m.distance)) continue;
		m.origin.z+=m.kind==Zone?0:48;
		markers[count++]=m;
	}
	// Bases first, then nearby control points. Stable ties prevent flickering
	// on symmetrical maps; only bounded objective references are visited/frame.
	std::sort(markers,markers+count,[](const Marker& a,const Marker& b) {
		if ((a.kind==Base)!=(b.kind==Base)) return a.kind==Base;
		return a.distance==b.distance?a.entity->entityNumber<b.entity->entityNumber:a.distance<b.distance;
	});
	const float width=480.f*renderSystem->GetScreenWidth()/Max(1,renderSystem->GetScreenHeight());
	const float scale=idMath::ClampFloat(.75f,1.5f,cvarSystem->GetCVarFloat("ui_hudScale"));
	const float safe=idMath::ClampFloat(0,10,cvarSystem->GetCVarFloat("ui_hudSafeInset"))*.01f;
	const float marginX=Max(38.f*scale,width*safe),marginY=Max(80.f*scale,480.f*safe);
	const float tanX=tanf(DEG2RAD(view->fov_x)*.5f),tanY=tanf(DEG2RAD(view->fov_y)*.5f);
	Painter paint(640.f/width);
	int selected[MaxVisible],drawn=0;
	for (int i=0;i<count && drawn<MaxVisible;++i) {
		Marker& m=markers[i]; const idVec3 delta=m.origin-projectionOrigin;
		const float right=-(delta*projectionAxis[1]),up=delta*projectionAxis[2],forward=delta*projectionAxis[0];
		const bool projected=stereo ? objectiveMarker::ProjectOnHud(right,up,forward,hudDistance,hudWidth,hudOffset,
			width,480,marginX,marginY,m.position) :
			objectiveMarker::Project(right,up,forward,tanX,tanY,width,480,marginX,marginY,m.position);
		if (!projected) continue;
		bool hidden=false;
		for (int j=0;j<drawn;++j) {
			const auto& p=markers[selected[j]].position;
			if (objectiveMarker::Overlaps(m.position.x,m.position.y,18*scale,18*scale,p.x,p.y,18*scale,18*scale)) hidden=true;
		}
		if (!hidden) selected[drawn++]=i;
	}
	// Select every symbol before deciding which distances fit. A later symbol
	// must not cover a distance that an earlier draw has already submitted.
	bool distances[MaxVisible]={};
	for (int i=0;i<drawn;++i) {
		Marker& m=markers[selected[i]]; const auto& p=m.position;
		bool details=p.emphasis>.65f;
		for (int j=0;j<drawn;++j) if (i!=j) {
			const auto& other=markers[selected[j]].position;
			if (objectiveMarker::Overlaps(p.x,p.y+23*scale,30*scale,6*scale,other.x,other.y,18*scale,18*scale) ||
				(distances[j] && objectiveMarker::Overlaps(p.x,p.y+23*scale,30*scale,6*scale,other.x,other.y+23*scale,30*scale,6*scale)))
				details=false;
		}
		distances[i]=details;
		int owner=m.team; bool locked=false;
		flagState_t flag=FS_AT_BASE;
		if (m.kind==Base && state->IsType(rvCTFGameState::GetClassType())) {
			flag=static_cast<rvCTFGameState*>(state)->GetFlagState(m.team);
		} else if (m.kind==Zone) {
			owner=ZoneOwner(m.entity,zoneCount);
			locked=(m.team==viewer->team || m.team>=TEAM_MAX) &&
				m.entity->spawnArgs.GetBool("requiresDeadZonePowerup","1") && !viewer->PowerUpActive(POWERUP_DEADZONE);
		}
		const float alpha=p.emphasis*(p.edge?.78f:1.f)*idMath::ClampFloat(0,1,cvarSystem->GetCVarFloat("ui_hudOpacity"));
		idVec4 color=owner==TEAM_MARINE?idVec4(.67f,.89f,.33f,alpha):
			owner==TEAM_STROGG?idVec4(1,.56f,0,alpha):idVec4(.87f,.92f,.77f,alpha);
		const float x=p.x,y=p.y,r=11*scale;
		const idVec2 diamond[4]={idVec2(x,y-r-2*scale),idVec2(x+r+2*scale,y),idVec2(x,y+r+2*scale),idVec2(x-r-2*scale,y)};
		paint.Polygon(diamond,idVec4(0,0,0,.48f*alpha));
		paint.Outline(diamond,.8f*scale,idVec4(color.x,color.y,color.z,alpha*.65f));
		if (m.kind==Base) paint.Flag(x,y,scale,flag,color);
		else paint.Zone(x,y,scale,owner,locked,color);
		if (p.edge) {
			const idVec2 direction(p.directionX,p.directionY),normal(-p.directionY,p.directionX),center(x,y);
			const idVec2 tip=center+direction*(21*scale),tail=center+direction*(16*scale);
			paint.Line(tail.x+normal.x*3*scale,tail.y+normal.y*3*scale,tip.x,tip.y,1.4f*scale,color);
			paint.Line(tail.x-normal.x*3*scale,tail.y-normal.y*3*scale,tip.x,tip.y,1.4f*scale,color);
		}
		if (details) {
			const int metres=idMath::ClampInt(0,9999,idMath::Ftoi(m.distance*.0254f+.5f));
			const idStr distance=va(common->GetLocalizedString("#str_231325"),metres);
			paint.Text(distance.c_str(),x,y+16*scale,scale,56,idVec4(.9f,.93f,.85f,alpha*.85f));
		}
	}
	paint.Draw();
}
