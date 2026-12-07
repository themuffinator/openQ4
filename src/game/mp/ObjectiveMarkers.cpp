// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "../Game_local.h"
#include "GameState.h"
#include "GameTypes.h"
#include "CTF.h"
#include "Horde.h"
#include "HordeRadar.h"
#include "ObjectiveMarkerLayout.h"
#include "../gamesys/HudPrimitives.h"

idCVar hud_objectiveMarkers("hud_objectiveMarkers", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"show multiplayer objective locations, status and distance");
idCVar hud_hordeRadar("hud_hordeRadar", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_INTEGER,
	"Horde tactical radar placement (0 = off, 1 = top-left, 2 = top-right, 3 = bottom-left)", 0, 3);
idCVar hud_hordeRadarScale("hud_hordeRadarScale", "1.0", CVAR_GAME | CVAR_ARCHIVE | CVAR_FLOAT,
	"Horde tactical radar size multiplier (0.7 to 1.6)", 0.7f, 1.6f);
idCVar hud_hordeRadarRange("hud_hordeRadarRange", "1400", CVAR_GAME | CVAR_ARCHIVE | CVAR_FLOAT,
	"Horde tactical radar detection range in world units (600 to 3000)", 600.0f, 3000.0f);

namespace {
constexpr int MaxVisible = 8;
constexpr int MaxObjectives = 64;
enum Kind { Base, Zone, Assault };
struct Marker {
	idEntity* entity = nullptr;
	idEntity* zoneAffect = nullptr;
	Kind kind = Base;
	int team = TEAM_NONE;
	bool requiresPowerup = false;
	idVec3 origin;
	float distance = 0;
	objectiveMarker::Placement position;
};

const idMaterial* gWhiteMaterial = nullptr;

float CachedCVarFloat(idCVar*& cache, const char* name) {
	if (!cache) cache = cvarSystem->Find(name);
	return cache ? cache->GetFloat() : cvarSystem->GetCVarFloat(name);
}

bool CachedCVarBool(idCVar*& cache, const char* name) {
	if (!cache) cache = cvarSystem->Find(name);
	return cache ? cache->GetBool() : cvarSystem->GetCVarBool(name);
}

bool IsZone(idEntity* entity) {
	const int zone = entity->spawnArgs.GetInt("controlZone");
	return zone >= 1 && zone <= 3 && entity->IsType(idTrigger_Multi::GetClassType());
}

// The existing DeadZone protocol publishes each authored entityAffect's shader
// state. Never assign the aggregate HUD's last owner to every zone on a custom
// multi-zone map. Without a per-zone visual target, only a single-zone map can
// safely use that aggregate state. Unknown remains a location-only marker.
int ZoneOwner(idEntity* target, int zoneCount) {
	rvGameState* state = gameLocal.mpGame.GetGameState();
	if (!state || !state->IsType(riDZGameState::GetClassType())) return -1;
	auto* dz = static_cast<riDZGameState*>(state);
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
	Painter(float scaleX) : xScale(scaleX), white(gWhiteMaterial ? gWhiteMaterial : (gWhiteMaterial = declManager->FindMaterial("_white"))) {}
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
	void Triangle(idVec2 a,idVec2 b,idVec2 c,const idVec4& color) {
		// Enforce clockwise winding on the y-down canvas so both retained RmlUi
		// and the stock GUI renderer render the triangle consistently.
		if ((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x)<0.f) {
			const idVec2 tmp=b; b=c; c=tmp;
		}
		const idVec2 tri[4]={a,b,c,c};
		Polygon(tri,color);
	}
	void OctagonFill(float cx,float cy,float half,float cut,const idVec4& fill) {
		const float c=Min(cut,half*.95f);
		const float x0=cx-half,x1=cx+half,y0=cy-half,y1=cy+half;
		const idVec2 topQ[4]={idVec2(x0+c,y0),idVec2(x1-c,y0),idVec2(x1,y0+c),idVec2(x0,y0+c)};
		const idVec2 midQ[4]={idVec2(x0,y0+c),idVec2(x1,y0+c),idVec2(x1,y1-c),idVec2(x0,y1-c)};
		const idVec2 botQ[4]={idVec2(x0,y1-c),idVec2(x1,y1-c),idVec2(x1-c,y1),idVec2(x0+c,y1)};
		Polygon(topQ,fill);
		Polygon(midQ,fill);
		Polygon(botQ,fill);
	}
	void OctagonRing(float cx,float cy,float half,float cut,float width,const idVec4& color) {
		const float c=Min(cut,half*.95f);
		const float x0=cx-half,x1=cx+half,y0=cy-half,y1=cy+half;
		const idVec2 v[8]={
			idVec2(x0+c,y0),idVec2(x1-c,y0),
			idVec2(x1,y0+c),idVec2(x1,y1-c),
			idVec2(x1-c,y1),idVec2(x0+c,y1),
			idVec2(x0,y1-c),idVec2(x0,y0+c)
		};
		for (int i=0;i<8;++i) {
			Line(v[i].x,v[i].y,v[(i+1)%8].x,v[(i+1)%8].y,width,color);
		}
	}
	void OctagonCorners(float cx,float cy,float half,float cut,float width,const idVec4& color) {
		// Accentuate the four 45-degree Quake 4 Marine chamfer bevels with crisp corner brackets
		const float c=Min(cut,half*.95f);
		const float stub=c*.34f;
		const float x0=cx-half,x1=cx+half,y0=cy-half,y1=cy+half;
		// Top-left bevel
		Line(x0,y0+c+stub,x0,y0+c,width,color);
		Line(x0,y0+c,x0+c,y0,width,color);
		Line(x0+c,y0,x0+c+stub,y0,width,color);
		// Top-right bevel
		Line(x1-c-stub,y0,x1-c,y0,width,color);
		Line(x1-c,y0,x1,y0+c,width,color);
		Line(x1,y0+c,x1,y0+c+stub,width,color);
		// Bottom-right bevel
		Line(x1,y1-c-stub,x1,y1-c,width,color);
		Line(x1,y1-c,x1-c,y1,width,color);
		Line(x1-c,y1,x1-c-stub,y1,width,color);
		// Bottom-left bevel
		Line(x0+c+stub,y1,x0+c,y1,width,color);
		Line(x0+c,y1,x0,y1-c,width,color);
		Line(x0,y1-c,x0,y1-c-stub,width,color);
	}
	void Diamond(float x,float y,float r,const idVec4& color) {
		const idVec2 d[4]={idVec2(x,y-r),idVec2(x+r,y),idVec2(x,y+r),idVec2(x-r,y)};
		Polygon(d,color);
	}
	void DiamondOutline(float x,float y,float r,float width,const idVec4& color) {
		const idVec2 d[4]={idVec2(x,y-r),idVec2(x+r,y),idVec2(x,y+r),idVec2(x-r,y)};
		Outline(d,width,color);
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

idVec2 RadarOctagonEdge(float cx,float cy,float half,float cut,float angleRad) {
	const float dx=sinf(angleRad);
	const float dy=-cosf(angleRad);
	const float ax=fabsf(dx);
	const float ay=fabsf(dy);
	const float maxAxis=Max(ax,ay);
	const float sumAxis=ax+ay;
	float t=1e9f;
	if (maxAxis>1e-5f) {
		t=Min(t,half/maxAxis);
	}
	if (sumAxis>1e-5f) {
		t=Min(t,(2.f*half-cut)/sumAxis);
	}
	return idVec2(cx+dx*t,cy+dy*t);
}

// Client-side static monster radar echoes captured only as the sweep beam crosses each threat.
struct HordeRadarScanState {
	horde::radarEcho_t echoes[horde::RADAR_MAX_ECHOES];
	int count=0;
	int lastTime=-1;
	int lastWave=-1;
	int lastPhase=-1;
	float prevSweep=0.f;
	float prevViewerYaw=0.f;
	bool hasPrevYaw=false;

	void Reset() {
		count=0;
		lastTime=-1;
		lastWave=-1;
		lastPhase=-1;
		prevSweep=0.f;
		prevViewerYaw=0.f;
		hasPrevYaw=false;
	}

	void RecordEcho(float x,float y,float z,int kind,int now) {
		for (int i=0;i<count;++i) {
			if (echoes[i].kind==kind && now-echoes[i].scanTime<horde::RADAR_ECHO_DEDUP_MSEC) {
				const float dx=echoes[i].x-x,dy=echoes[i].y-y,dz=echoes[i].z-z;
				if (dx*dx+dy*dy+dz*dz<=horde::RADAR_ECHO_DEDUP_DIST_SQR) {
					echoes[i].x=x; echoes[i].y=y; echoes[i].z=z; echoes[i].scanTime=now;
					return;
				}
			}
		}
		int slot=count;
		if (slot>=horde::RADAR_MAX_ECHOES) {
			slot=0;
			for (int i=1;i<count;++i) {
				if (echoes[i].scanTime<echoes[slot].scanTime) slot=i;
			}
		} else {
			count++;
		}
		echoes[slot]={x,y,z,kind,now};
	}

	void Prune(int now) {
		for (int i=count-1;i>=0;--i) {
			const int age=now-echoes[i].scanTime;
			if (age<0 || age>=horde::RADAR_ECHO_FADE_MSEC) {
				echoes[i]=echoes[--count];
			}
		}
	}
};

struct HordeBossTrailState {
	int wave=-1;
	float lastFrac=1.f;
	float trailFrac=1.f;
	int holdUntil=0;
	int lastTime=0;

	void Reset() {
		wave=-1;
		lastFrac=1.f;
		trailFrac=1.f;
		holdUntil=0;
		lastTime=0;
	}
};

HordeRadarScanState gHordeRadarScan;
HordeBossTrailState gHordeBossTrail;
}

void rvObjectiveMarkers::Clear() {
	objectives.Clear(); nextScan=0;
	gWhiteMaterial = nullptr;
	gHordeRadarScan.Reset();
	gHordeBossTrail.Reset();
}

void rvObjectiveMarkers::Discover() {
	objectives.Clear();
	const bool flags=gameLocal.IsFlagGameType();
	for (idEntity* e=gameLocal.spawnedEntities.Next();e;e=e->spawnNode.Next()) {
		const bool base=flags && e->IsType(rvItemCTFFlag::GetClassType()) && !e->spawnArgs.GetBool("dropped");
		const bool zone=gameLocal.gameType==GAME_DEADZONE && IsZone(e);
		const bool assault=flags && e->IsType(rvCTF_AssaultPoint::GetClassType());
		if ((base || zone || assault) && objectives.Num()<MaxObjectives) {
			ObjectiveRef& ref=objectives.Alloc();
			ref.entity=e;
			ref.zoneAffect=nullptr;
			ref.requiresPowerup=false;
			if (zone) {
				ref.kind=Zone;
				ref.team=e->spawnArgs.GetInt("controlZone")-1;
				ref.requiresPowerup=e->spawnArgs.GetBool("requiresDeadZonePowerup","1");
				const char* affectName=e->spawnArgs.GetString("entityAffect");
				if (affectName && affectName[0]!='\0') {
					ref.zoneAffect=gameLocal.FindEntity(affectName);
				}
			} else if (assault) {
				ref.kind=Assault;
				ref.team=TEAM_NONE;
			} else {
				ref.kind=Base;
				ref.team=e->spawnArgs.GetInt("team","-1");
			}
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

	static idCVar* cvHudScale=nullptr;
	static idCVar* cvHudSafeInset=nullptr;
	static idCVar* cvHudOpacity=nullptr;

	if (isHorde) {
		const rvHordeGameState* horde=gameLocal.mpGame.GetHordeState();
		if (!horde) return;
		if (local && local->spectating && local->spectator!=viewer->entityNumber && local!=viewer) return;
		const bool viewerAlive=(viewer->health>0 && !viewer->spectating);
		const float width=480.f*renderSystem->GetScreenWidth()/Max(1,renderSystem->GetScreenHeight());
		const float scale=idMath::ClampFloat(.75f,1.5f,CachedCVarFloat(cvHudScale,"ui_hudScale"));
		const float safe=idMath::ClampFloat(0,10,CachedCVarFloat(cvHudSafeInset,"ui_hudSafeInset"))*.01f;
		const float hudOpacity=idMath::ClampFloat(0,1,CachedCVarFloat(cvHudOpacity,"ui_hudOpacity"));
		const bool drawBossBar=(phase==GAMEON && horde->GetBossMaxHealth()>0 && horde->GetBossHealth()>0);
		const int wildcard=horde->GetWaveWildcard();
		const bool drawWildcard=(phase==GAMEON && wildcard>horde::WILDCARD_NONE && wildcard<horde::WILDCARD_COUNT);
		const bool drawRally=(phase==GAMEON && horde->GetRallyTarget()>0);
		const int myTier=viewerAlive ? horde->GetMomentumTier(viewer->entityNumber) : 0;
		const bool drawMomentum=(phase==GAMEON && viewerAlive && myTier>0);
		const bool drawMarkers=(phase==GAMEON && viewerAlive && hud_objectiveMarkers.GetBool() && !viewer->IsZoomed() && horde->GetMarkerCount()>0);
		const int radarMode=hud_hordeRadar.GetInteger();
		const bool drawRadar=((phase==WARMUP || phase==COUNTDOWN || phase==GAMEON) && viewerAlive && radarMode>0 && !viewer->IsZoomed());
		if (!drawBossBar && !drawWildcard && !drawRally && !drawMomentum && !drawMarkers && !drawRadar) return;

		Painter paint(640.f/width);
		const float cx=width*.5f;
		float topStackY=Max(58.f*scale,480.f*safe+40.f*scale);

		if (drawBossBar) {
			const int hp=horde->GetBossHealth();
			const int maxHp=Max(1,horde->GetBossMaxHealth());
			const float frac=idMath::ClampFloat(0.f,1.f,float(hp)/float(maxHp));
			// Smooth trailing damage-drain segment so heavy bursts read immediately
			// without stuttering during sustained beam/automatic fire.
			if (gHordeBossTrail.wave!=horde->GetWave() || frac>gHordeBossTrail.trailFrac ||
				gameLocal.time<gHordeBossTrail.lastTime || gameLocal.time-gHordeBossTrail.lastTime>1000) {
				gHordeBossTrail.wave=horde->GetWave();
				gHordeBossTrail.lastFrac=frac;
				gHordeBossTrail.trailFrac=frac;
				gHordeBossTrail.holdUntil=gameLocal.time;
			} else {
				if (frac<gHordeBossTrail.lastFrac && gHordeBossTrail.trailFrac<=gHordeBossTrail.lastFrac+.002f) {
					gHordeBossTrail.holdUntil=gameLocal.time+140;
				}
				if (frac<gHordeBossTrail.trailFrac && gameLocal.time>=gHordeBossTrail.holdUntil) {
					const float dt=idMath::ClampFloat(0.f,.1f,(gameLocal.time-gHordeBossTrail.lastTime)*.001f);
					gHordeBossTrail.trailFrac=Max(frac,gHordeBossTrail.trailFrac-dt*.45f);
				}
				gHordeBossTrail.lastFrac=frac;
			}
			gHordeBossTrail.lastTime=gameLocal.time;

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

			const float trailW=barW*gHordeBossTrail.trailFrac;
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

		if (drawRadar) {
			const float rScale=idMath::ClampFloat(.7f,1.6f,hud_hordeRadarScale.GetFloat());
			const float rUnit=scale*rScale;
			const float half=44.f*rUnit;
			const float cut=half*horde::RADAR_CHAMFER_RATIO;
			const float innerHalf=half-3.2f*rUnit;
			const float innerCut=innerHalf*horde::RADAR_CHAMFER_RATIO;
			const float blipR=innerHalf-2.2f*rUnit;

			const float footH=12.5f*rUnit;
			float rx=0.f,ry=0.f;
			if (radarMode==2) {
				rx=width-Max(14.f*scale,width*safe+6.f*scale)-half;
				const float topPad=drawMomentum ? Max(118.f*scale,480.f*safe+98.f*scale) : Max(104.f*scale,480.f*safe+84.f*scale);
				ry=topPad+half;
			} else if (radarMode==3) {
				rx=Max(12.f*scale,width*safe+6.f*scale)+half;
				ry=480.f-Max(66.f*scale,480.f*safe+58.f*scale)-footH-4.f*rUnit-half;
			} else {
				// Top-left below the MP timer + WAVE status bars (which occupy y ~ 82..126 in 480p coords)
				rx=Max(12.f*scale,width*safe+6.f*scale)+half;
				ry=Max(134.f*scale,480.f*safe+116.f*scale)+half;
			}

			// Subtle outer shadow halo + deep Marine olive-slate tactical glass backing
			paint.OctagonFill(rx,ry,half+1.6f*rUnit,cut+.5f*rUnit,idVec4(0.f,0.f,0.f,.34f*hudOpacity));
			paint.OctagonFill(rx,ry,half,cut,idVec4(.022f,.038f,.026f,.74f*hudOpacity));

			// Forward heading-up FOV cone matching the viewer's horizontal field of view
			const float halfFovRad=DEG2RAD(idMath::ClampFloat(60.f,115.f,view->fov_x)*.5f);
			const int fovSteps=12;
			const idVec2 rCenter(rx,ry);
			const idVec4 fovFill(.56f,.84f,.32f,.085f*hudOpacity);
			for (int s=0;s<fovSteps;++s) {
				const float a0=-halfFovRad+(2.f*halfFovRad)*float(s)/float(fovSteps);
				const float a1=-halfFovRad+(2.f*halfFovRad)*float(s+1)/float(fovSteps);
				paint.Triangle(rCenter,
					RadarOctagonEdge(rx,ry,innerHalf,innerCut,a0),
					RadarOctagonEdge(rx,ry,innerHalf,innerCut,a1),
					fovFill);
			}
			const idVec2 fovL=RadarOctagonEdge(rx,ry,innerHalf,innerCut,-halfFovRad);
			const idVec2 fovR=RadarOctagonEdge(rx,ry,innerHalf,innerCut,halfFovRad);
			const idVec4 fovEdge(.66f,.88f,.38f,.22f*hudOpacity);
			paint.Line(rx,ry,fovL.x,fovL.y,.65f*rUnit,fovEdge);
			paint.Line(rx,ry,fovR.x,fovR.y,.65f*rUnit,fovEdge);

			// Subtle rotating phosphor sweep beam (1 revolution every ~3.14s)
			const float sweepRad=horde::RadarSweepAngle(gameLocal.time);
			static const float sweepAlphas[4]={.105f,.062f,.032f,.014f};
			const float sliceRad=DEG2RAD(6.f);
			for (int s=0;s<4;++s) {
				const float a0=sweepRad-sliceRad*float(s+1);
				const float a1=sweepRad-sliceRad*float(s);
				paint.Triangle(rCenter,
					RadarOctagonEdge(rx,ry,innerHalf,innerCut,a0),
					RadarOctagonEdge(rx,ry,innerHalf,innerCut,a1),
					idVec4(.58f,.88f,.36f,sweepAlphas[s]*hudOpacity));
			}
			const idVec2 sweepTip=RadarOctagonEdge(rx,ry,innerHalf,innerCut,sweepRad);
			paint.Line(rx,ry,sweepTip.x,sweepTip.y,.75f*rUnit,idVec4(.72f,.94f,.46f,.25f*hudOpacity));

			// Concentric 50% octagonal range ring and broken tactical crosshairs
			const idVec4 gridCol(.54f,.70f,.36f,.24f*hudOpacity);
			paint.OctagonRing(rx,ry,innerHalf*.5f,innerCut*.5f,.65f*rUnit,gridCol);
			const float gap=innerHalf*.24f;
			const float arm=innerHalf*.94f;
			paint.Line(rx,ry-gap,rx,ry-arm,.65f*rUnit,gridCol);
			paint.Line(rx,ry+gap,rx,ry+arm,.65f*rUnit,gridCol);
			paint.Line(rx-gap,ry,rx-arm,ry,.65f*rUnit,gridCol);
			paint.Line(rx+gap,ry,rx+arm,ry,.65f*rUnit,gridCol);

			// Inner hairline bezel, main olive-steel frame, 45-degree corner brackets, and top nose tick
			paint.OctagonRing(rx,ry,innerHalf,innerCut,.65f*rUnit,idVec4(.48f,.62f,.32f,.26f*hudOpacity));
			paint.OctagonRing(rx,ry,half,cut,1.05f*rUnit,idVec4(.54f,.64f,.34f,.86f*hudOpacity));
			paint.OctagonCorners(rx,ry,half,cut,1.45f*rUnit,idVec4(.80f,.86f,.44f,.94f*hudOpacity));
			paint.Line(rx,ry-half-1.f*rUnit,rx,ry-half+3.8f*rUnit,1.35f*rUnit,idVec4(.88f,.94f,.52f,.92f*hudOpacity));

			// Project server-replicated radar contacts relative to viewer's feet origin & camera heading.
			// Allies stay live; monster contacts are captured statically only when the radar sweep
			// beam crosses their bearing and fade out over the revolution (phosphor decay).
			const idVec3 viewerPos=viewer->GetPhysics() ? viewer->GetPhysics()->GetOrigin() : view->vieworg;
			const idVec2 fwd2(view->viewaxis[0].x,view->viewaxis[0].y);
			float viewerYaw=(fwd2.LengthSqr()>1e-4f) ? RAD2DEG(atan2f(fwd2.y,fwd2.x)) : viewer->viewAngles.yaw;
			vrFrameState_t vrFrame;
			float vrTrackingYaw=0.0f;
			if (viewer->GetVRView(vrFrame,vrTrackingYaw) && vrFrame.head.valid) {
				viewerYaw=idMath::AngleNormalize360(vrTrackingYaw+VR_PoseHeading(vrFrame.head));
			}
			const float radarRange=idMath::ClampFloat(600.f,3000.f,hud_hordeRadarRange.GetFloat());

			const int waveNow=horde->GetWave();
			const int phaseNow=static_cast<int>(phase);
			const bool radarReset=(gHordeRadarScan.lastTime<0 || gameLocal.time<gHordeRadarScan.lastTime ||
				gameLocal.time-gHordeRadarScan.lastTime>1000 || waveNow!=gHordeRadarScan.lastWave ||
				phaseNow!=gHordeRadarScan.lastPhase);
			if (radarReset) {
				gHordeRadarScan.Reset();
				gHordeRadarScan.lastWave=waveNow;
				gHordeRadarScan.lastPhase=phaseNow;
				gHordeRadarScan.lastTime=gameLocal.time;
				gHordeRadarScan.prevSweep=sweepRad;
				gHordeRadarScan.prevViewerYaw=viewerYaw;
				gHordeRadarScan.hasPrevYaw=true;
			}
			const float prevSweep=gHordeRadarScan.prevSweep;
			const float prevYaw=gHordeRadarScan.hasPrevYaw ? gHordeRadarScan.prevViewerYaw : viewerYaw;
			const bool beamMoved=(!radarReset && gameLocal.time>gHordeRadarScan.lastTime);
			gHordeRadarScan.prevSweep=sweepRad;
			gHordeRadarScan.prevViewerYaw=viewerYaw;
			gHordeRadarScan.hasPrevYaw=true;
			gHordeRadarScan.lastTime=gameLocal.time;
			gHordeRadarScan.Prune(gameLocal.time);

			struct RadarEntry {
				int kind;
				float fade;
				float flash;
				horde::radarBlipProjection_t proj;
			};
			RadarEntry entries[horde::RADAR_MAX_ECHOES+horde::RADAR_MAX_BLIPS];
			int entryCount=0;
			const int rawCount=Min(horde->GetRadarCount(),(int)horde::RADAR_MAX_BLIPS);
			for (int i=0;i<rawCount;++i) {
				float bx=0.f,by=0.f,bz=0.f;
				int kind=horde::RADAR_REGULAR;
				horde::UnpackRadarContact(horde->GetRadarBlip(i),bx,by,bz,kind);
				if (kind==horde::RADAR_ALLY) {
					const float dx=bx-viewerPos.x,dy=by-viewerPos.y,dz=bz-viewerPos.z;
					if (dx*dx+dy*dy<1600.f && fabsf(dz)<72.f) {
						continue;	// omit self blip at center
					}
					entries[entryCount].kind=kind;
					entries[entryCount].fade=1.f;
					entries[entryCount].flash=0.f;
					entries[entryCount].proj=horde::ProjectRadarBlip(
						viewerPos.x,viewerPos.y,viewerPos.z,viewerYaw,bx,by,bz,radarRange,horde::RADAR_CHAMFER_RATIO);
					entryCount++;
				} else if (beamMoved) {
					const horde::radarBlipProjection_t liveProj=horde::ProjectRadarBlip(
						viewerPos.x,viewerPos.y,viewerPos.z,viewerYaw,bx,by,bz,radarRange,horde::RADAR_CHAMFER_RATIO);
					const horde::radarBlipProjection_t prevProj=horde::ProjectRadarBlip(
						viewerPos.x,viewerPos.y,viewerPos.z,prevYaw,bx,by,bz,radarRange,horde::RADAR_CHAMFER_RATIO);
					const bool atCenter=(liveProj.nx*liveProj.nx+liveProj.ny*liveProj.ny)<1e-4f;
					const float curAngle=horde::RadarBlipAngle(liveProj.nx,liveProj.ny);
					const float prevAngle=horde::RadarBlipAngle(prevProj.nx,prevProj.ny);
					if (atCenter || horde::RadarBeamCrossed(prevSweep,sweepRad,prevAngle,curAngle)) {
						gHordeRadarScan.RecordEcho(bx,by,bz,kind,gameLocal.time);
					}
				}
			}

			for (int i=0;i<gHordeRadarScan.count;++i) {
				const horde::radarEcho_t& echo=gHordeRadarScan.echoes[i];
				const int age=gameLocal.time-echo.scanTime;
				const float fade=horde::RadarEchoFade(age);
				if (fade<=0.01f) {
					continue;
				}
				const float flash=(age>=0 && age<horde::RADAR_ECHO_FLASH_MSEC)
					? (1.f-float(age)/float(horde::RADAR_ECHO_FLASH_MSEC)) : 0.f;
				entries[entryCount].kind=echo.kind;
				entries[entryCount].fade=fade;
				entries[entryCount].flash=flash;
				entries[entryCount].proj=horde::ProjectRadarBlip(
					viewerPos.x,viewerPos.y,viewerPos.z,viewerYaw,echo.x,echo.y,echo.z,radarRange,horde::RADAR_CHAMFER_RATIO);
				entryCount++;
			}

			// Draw in priority z-order: allies -> regular Strogg -> champions -> bosses
			const float pulse=.80f+.20f*sinf(float(gameLocal.time)*.010f);
			static const int drawOrder[4]={horde::RADAR_ALLY,horde::RADAR_REGULAR,horde::RADAR_CHAMPION,horde::RADAR_BOSS};
			for (int pIdx=0;pIdx<4;++pIdx) {
				const int wantKind=drawOrder[pIdx];
				for (int i=0;i<entryCount;++i) {
					if (entries[i].kind!=wantKind) continue;
					const auto& pr=entries[i].proj;
					const float px=rx+pr.nx*blipR;
					const float py=ry+pr.ny*blipR;
					const float dim=pr.clamped ? .80f : 1.f;
					const float sz=pr.clamped ? .82f : 1.f;
					const float alpha=dim*entries[i].fade*hudOpacity;
					const float pingBoost=entries[i].flash;
					idVec4 caratCol(.92f,.92f,.84f,.85f*alpha);
					float caratOff=3.2f*rUnit;

					if (wantKind==horde::RADAR_BOSS) {
						const float outerR=(3.8f+.5f*pulse)*rUnit*sz;
						const float coreR=2.3f*rUnit*sz;
						if (pingBoost>0.f) {
							paint.DiamondOutline(px,py,outerR+(1.f-pingBoost)*2.4f*rUnit,.85f*rUnit,idVec4(1.f,.88f,.44f,.72f*pingBoost*hudOpacity));
						}
						paint.Diamond(px,py,outerR+.9f*rUnit,idVec4(0.f,0.f,0.f,.65f*alpha));
						paint.DiamondOutline(px,py,outerR,1.1f*rUnit,idVec4(1.f,.80f,.24f,.96f*alpha));
						paint.Diamond(px,py,coreR,idVec4(1.f,.22f,.12f,.98f*alpha));
						caratCol=idVec4(1.f,.82f,.32f,.92f*alpha);
						caratOff=outerR+1.6f*rUnit;
					} else if (wantKind==horde::RADAR_CHAMPION) {
						const float outerR=(3.0f+.35f*pulse)*rUnit*sz;
						const float coreR=1.75f*rUnit*sz;
						if (pingBoost>0.f) {
							paint.DiamondOutline(px,py,outerR+(1.f-pingBoost)*2.0f*rUnit,.80f*rUnit,idVec4(.64f,.96f,1.f,.68f*pingBoost*hudOpacity));
						}
						paint.Diamond(px,py,outerR+.8f*rUnit,idVec4(0.f,0.f,0.f,.60f*alpha));
						paint.DiamondOutline(px,py,outerR,.95f*rUnit,idVec4(.34f,.88f,1.f,.94f*alpha));
						paint.Diamond(px,py,coreR,idVec4(.76f,.96f,1.f,.96f*alpha));
						caratCol=idVec4(.48f,.92f,1.f,.90f*alpha);
						caratOff=outerR+1.4f*rUnit;
					} else if (wantKind==horde::RADAR_ALLY) {
						const float allyR=2.0f*rUnit*sz;
						paint.Diamond(px,py,allyR+.8f*rUnit,idVec4(0.f,0.f,0.f,.58f*alpha));
						paint.Diamond(px,py,allyR,idVec4(.52f,.92f,.34f,.92f*alpha));
						caratCol=idVec4(.64f,.95f,.46f,.85f*alpha);
						caratOff=allyR+1.4f*rUnit;
					} else {
						const float foeR=2.25f*rUnit*sz;
						if (pingBoost>0.f) {
							paint.DiamondOutline(px,py,foeR+(1.f-pingBoost)*1.8f*rUnit,.75f*rUnit,idVec4(1.f,.76f,.34f,.65f*pingBoost*hudOpacity));
						}
						paint.Diamond(px,py,foeR+.8f*rUnit,idVec4(0.f,0.f,0.f,.58f*alpha));
						paint.Diamond(px,py,foeR,idVec4(1.f,.48f,.05f,.94f*alpha));
						caratCol=idVec4(1.f,.68f,.26f,.85f*alpha);
						caratOff=foeR+1.4f*rUnit;
					}

					// Elevation carat (^ above / v below when +/-96u off viewer's floor)
					if (pr.elevation==horde::RADAR_ABOVE) {
						const float cw=1.7f*rUnit,ch=1.4f*rUnit;
						paint.Line(px-cw,py-caratOff,px,py-caratOff-ch,.8f*rUnit,caratCol);
						paint.Line(px,py-caratOff-ch,px+cw,py-caratOff,.8f*rUnit,caratCol);
					} else if (pr.elevation==horde::RADAR_BELOW) {
						const float cw=1.7f*rUnit,ch=1.4f*rUnit;
						paint.Line(px-cw,py+caratOff,px,py+caratOff+ch,.8f*rUnit,caratCol);
						paint.Line(px,py+caratOff+ch,px+cw,py+caratOff,.8f*rUnit,caratCol);
					}
				}
			}

			// Crisp center Marine directional chevron pointing UP (always topmost)
			const idVec2 tip(rx,ry-4.2f*rUnit);
			const idVec2 leftW(rx-3.1f*rUnit,ry+2.7f*rUnit);
			const idVec2 rightW(rx+3.1f*rUnit,ry+2.7f*rUnit);
			const idVec2 notch(rx,ry+.9f*rUnit);
			const idVec4 chevShadow(0.f,0.f,0.f,.75f*hudOpacity);
			const idVec4 chevFill(.92f,.98f,.78f,.96f*hudOpacity);
			paint.Triangle(idVec2(tip.x,tip.y-.9f*rUnit),idVec2(leftW.x-.8f*rUnit,leftW.y+.8f*rUnit),idVec2(notch.x,notch.y+.9f*rUnit),chevShadow);
			paint.Triangle(idVec2(tip.x,tip.y-.9f*rUnit),idVec2(notch.x,notch.y+.9f*rUnit),idVec2(rightW.x+.8f*rUnit,rightW.y+.8f*rUnit),chevShadow);
			paint.Triangle(tip,leftW,notch,chevFill);
			paint.Triangle(tip,notch,rightW,chevFill);

			// Compact chamfered footer pill: "RADAR  36m"
			const int rangeMetres=idMath::ClampInt(1,999,idMath::Ftoi(radarRange*.0254f+.5f));
			const idStr rangeStr=va(common->GetLocalizedString("#str_231325"),rangeMetres);
			const idStr footerStr=va("%s  %s",common->GetLocalizedString("#str_41468"),rangeStr.c_str());
			const float footW=half*1.58f;
			const float fy0=ry+half+2.5f*rUnit;
			paint.ChamferBox(rx-footW*.5f,fy0,rx+footW*.5f,fy0+footH,3.f*rUnit,
				idVec4(.022f,.038f,.026f,.72f*hudOpacity),idVec4(.54f,.64f,.34f,.68f*hudOpacity),.75f*rUnit);
			paint.Text(footerStr.c_str(),rx,fy0+1.5f*rUnit,rUnit*.74f,footW-6.f*rUnit,idVec4(.86f,.92f,.72f,.92f*hudOpacity));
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
		static idCVar* cvVrHudDistance=nullptr;
		static idCVar* cvVrHudWidth=nullptr;
		static idCVar* cvVrHudOnSight=nullptr;
		static idCVar* cvVrHudHeightOffset=nullptr;
		// Keep these dimensions aligned with OpenXRSystem::EndFrame's HUD quad.
		hudDistance=idMath::ClampFloat(.5f,5.f,CachedCVarFloat(cvVrHudDistance,"vr_hudDistance"));
		hudWidth=idMath::ClampFloat(.3f,4.f,CachedCVarFloat(cvVrHudWidth,"vr_hudWidth"));
		hudOffset=vrFrame.aimMode==VR_AIM_HAND && !CachedCVarBool(cvVrHudOnSight,"vr_hudOnSight") ?
			CachedCVarFloat(cvVrHudHeightOffset,"vr_hudHeightOffset") : 0;
	}
	if (!nextScan || gameLocal.time>=nextScan || gameLocal.time<nextScan-1000) Discover();

	Marker markers[MaxObjectives]; int count=0,zoneCount=0;
	for (int i=0;i<objectives.Num();++i) {
		const ObjectiveRef& ref=objectives[i];
		idEntity* e=ref.entity.GetEntity();
		if (!e || e->GetInstance()!=viewer->GetInstance() || !e->GetPhysics()) continue;
		Marker m; m.entity=e; m.origin=e->GetPhysics()->GetOrigin();
		m.kind=static_cast<Kind>(ref.kind);
		m.team=ref.team;
		m.zoneAffect=ref.zoneAffect.GetEntity();
		m.requiresPowerup=ref.requiresPowerup;
		if (m.kind==Zone) {
			if (!(e->GetPhysics()->GetContents() & CONTENTS_TRIGGER)) continue;
			m.origin=e->GetPhysics()->GetAbsBounds().GetCenter(); ++zoneCount;
		} else if (m.kind==Assault) {
			auto* point=static_cast<rvCTF_AssaultPoint*>(e);
			if (state->IsType(rvCTFGameState::GetClassType()) && point->GetIndex()>=0 && point->GetIndex()<MAX_AP)
				m.team=static_cast<rvCTFGameState*>(state)->GetAPOwner(point->GetIndex());
		} else {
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
	const float scale=idMath::ClampFloat(.75f,1.5f,CachedCVarFloat(cvHudScale,"ui_hudScale"));
	const float safe=idMath::ClampFloat(0,10,CachedCVarFloat(cvHudSafeInset,"ui_hudSafeInset"))*.01f;
	const float hudOpacity=idMath::ClampFloat(0,1,CachedCVarFloat(cvHudOpacity,"ui_hudOpacity"));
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
			owner=ZoneOwner(m.zoneAffect,zoneCount);
			locked=(m.team==viewer->team || m.team>=TEAM_MAX) &&
				m.requiresPowerup && !viewer->PowerUpActive(POWERUP_DEADZONE);
		}
		const float alpha=p.emphasis*(p.edge?.78f:1.f)*hudOpacity;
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
