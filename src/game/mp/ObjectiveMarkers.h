// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
#pragma once

class rvObjectiveMarkers {
public:
	rvObjectiveMarkers() : nextScan(0) {}
	void Clear();
	void Draw(idPlayer* viewer, idUserInterface* hud, const renderView_t* view);
private:
	struct ObjectiveRef {
		idEntityPtr<idEntity>	entity;
		idEntityPtr<idEntity>	zoneAffect;
		int						kind;
		int						team;
		bool					requiresPowerup;
		ObjectiveRef &operator=( const ObjectiveRef &other ) {
			entity = other.entity.GetEntity();
			zoneAffect = other.zoneAffect.GetEntity();
			kind = other.kind;
			team = other.team;
			requiresPowerup = other.requiresPowerup;
			return *this;
		}
	};
	void Discover();
	idList<ObjectiveRef> objectives;
	int nextScan;
};
