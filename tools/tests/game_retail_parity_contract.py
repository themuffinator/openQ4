#!/usr/bin/env python3
"""Game code keeps shipped Quake 4 behaviour that reads like a bug.

Each check below pins SDK 1.4.2 behaviour that a clean-up already "fixed" once,
changing what the shipped game does:

* rvVehicleDriver::Think lerps a slowing path vehicle's throttle from the last
  node's to the target node's by targetDistance / initialDistance: the throttle
  drops at the start of the leg and climbs back as the vehicle nears the node,
  and the zero-distance guard stays;
* rvVehicle::IsFlipped counts pitch only nose-down: the SDK took Fabs of the
  comparison, not of the angle, so a vehicle pitched nose-up is never flipped
  (roll still counts both ways);
* rvVehicleHoverpad::RunPhysics adds 90 and 180 to an angle in radians, as the
  SDK did; the phases that gives are the GEV hover wobble that shipped;
* rvDarkMatterProjectile::Think does not limit its fly-damage tick to
  LAUNCHED: a tick due on the think in which the core explodes still lands;
* the enhanced articulated-figure and rigid-body contact caches always allow
  clip model id 0, because a spline mover (rvPhysics_Spline) has a clip model
  but reports none.

It also checks that rvVehicleWeapon::LaunchProjectile removes an entity its
def_projectile spawned that is not a projectile, and stops launching that def,
rather than leaving one stray entity behind per shot.
"""

from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
GAME = ROOT / "src" / "game"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"Required source file not found: {path}")
    return path.read_text(encoding="latin-1")


def skip_literal(text: str, index: int) -> int:
    """Index just past the string or character literal that starts at index."""
    quote = text[index]
    index += 1
    while index < len(text) and text[index] != quote:
        index += 2 if text[index] == "\\" else 1
    return index + 1


def strip_comments(text: str) -> str:
    out = []
    index = 0
    while index < len(text):
        if text.startswith("//", index):
            end = text.find("\n", index)
            index = len(text) if end < 0 else end
        elif text.startswith("/*", index):
            end = text.find("*/", index + 2)
            index = len(text) if end < 0 else end + 2
            out.append(" ")
        elif text[index] in "\"'":
            end = skip_literal(text, index)
            out.append(text[index:end])
            index = end
        else:
            out.append(text[index])
            index += 1
    return "".join(out)


def body(source: str, signature: str, context: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"{context}: missing {signature!r}")
    index = source.find("{", start + len(signature) - 1)
    depth = 0
    while 0 <= index < len(source):
        char = source[index]
        if char in "\"'":
            index = skip_literal(source, index)
            continue
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
        index += 1
    raise AssertionError(f"{context}: unbalanced body for {signature!r}")


def normalized(text: str) -> str:
    return " ".join(text.split())


def require(text: str, tokens: tuple[str, ...], context: str) -> None:
    for token in tokens:
        if token not in text:
            raise AssertionError(f"{context} lacks {token!r}")


def reject(text: str, pattern: str, context: str, reason: str) -> None:
    if re.search(pattern, text):
        raise AssertionError(f"{context}: {reason}")


def source_body(relative: str, signature: str) -> str:
    path = GAME / relative
    return normalized(body(strip_comments(read(path)), signature, relative))


def check_vehicle_throttle() -> None:
    think = source_body("vehicle/VehicleDriver.cpp", "void rvVehicleDriver::Think ( void )")
    require(think, (
        "if ( pathTargetInfo.throttle < lastPathTargetInfo.throttle && pathTargetInfo.initialDistance > FLT_EPSILON ) {",
        "desiredThrottle = idMath::Lerp( lastPathTargetInfo.throttle, pathTargetInfo.throttle, "
        "targetDistance / pathTargetInfo.initialDistance );",
    ), "rvVehicleDriver::Think")
    reject(think, r"Lerp\(\s*pathTargetInfo\.throttle\s*,\s*lastPathTargetInfo\.throttle", "rvVehicleDriver::Think",
           "the throttle lerp runs from the last node's throttle to the target node's, as in the SDK")


def check_vehicle_flip() -> None:
    flipped = source_body("vehicle/Vehicle.h", "ID_INLINE bool rvVehicle::IsFlipped( void ) const")
    require(flipped, (
        "idMath::Fabs( idMath::AngleNormalize180( renderEntity.axis.ToAngles().roll ) ) > 60.f",
        "idMath::AngleNormalize180( renderEntity.axis.ToAngles().pitch ) > 60.0f",
    ), "rvVehicle::IsFlipped")
    reject(flipped, r"Fabs\(\s*idMath::AngleNormalize180\(\s*renderEntity\.axis\.ToAngles\(\)\.pitch\s*\)\s*\)",
           "rvVehicle::IsFlipped", "pitch counts only nose-down, as in the shipped game")


def check_hover_wobble() -> None:
    physics = source_body("vehicle/VehicleParts.cpp", "void rvVehicleHoverpad::RunPhysics ( void )")
    start = physics.find("float angle = DEG2RAD(")
    end = physics.find("rnd = forceRandom * idMath::Sin( angle );")
    if start < 0 or end < start:
        raise AssertionError("rvVehicleHoverpad::RunPhysics lost its hover wobble")
    wobble = physics[start:end]
    require(wobble, (
        "if ( fl.left ) { angle += 90.0f; }",
        "if ( fl.front ) { angle += 180.0f; }",
    ), "the rvVehicleHoverpad::RunPhysics wobble")
    reject(wobble, r"HALF_PI|idMath::PI", "the rvVehicleHoverpad::RunPhysics wobble",
           "the SDK adds 90 and 180 to an angle in radians; its phases are the wobble that shipped")


def check_vehicle_weapon_spawn() -> None:
    launch = source_body("vehicle/VehicleParts.cpp", "void rvVehicleWeapon::LaunchProjectile(")
    check = launch.find("if ( !ent->IsType( idProjectile::GetClassType() ) ) {")
    cast = launch.find("projectile = ( idProjectile * )ent;")
    if check < 0 or cast < check:
        raise AssertionError("rvVehicleWeapon::LaunchProjectile must test the spawned entity before treating it as a projectile")
    branch = launch[check:launch.index("return;", check)]
    require(branch, (
        "gameLocal.Warning(",
        "ent->PostEventMS( &EV_Remove, 0 );",
        "projectileDef = NULL;",
    ), "the rvVehicleWeapon::LaunchProjectile non-projectile branch")


def check_dark_matter_tick() -> None:
    think = source_body("weapon/WeaponDarkMatterGun.cpp", "void rvDarkMatterProjectile::Think ( void )")
    require(think, (
        "idProjectile::Think ( );",
        "if ( !gameLocal.isClient && gameLocal.time > nextDamageTime ) {",
        "gameLocal.RadiusDamage ( GetPhysics()->GetOrigin(), this, owner, owner, NULL, radiusDamageDefName, 1.0f, &hitCount );",
    ), "rvDarkMatterProjectile::Think")
    reject(think, r"state\s*==\s*LAUNCHED[^{}]*nextDamageTime", "rvDarkMatterProjectile::Think",
           "the fly-damage tick also lands on the think in which the core explodes, as in the SDK")


def check_enhanced_spline_contacts() -> None:
    frame = source_body("physics/EnhancedArticulated.inl",
                        "bool idPhysics_AF::EnhancedContactFrame( int entityNum, int id, idVec3 &origin, idMat3 &axis ) const")
    require(frame, ("id >= Max( 1, physics->GetNumClipModels() ) || physics->GetContents( id ) == 0",),
            "idPhysics_AF::EnhancedContactFrame")
    caches = (
        ("physics/EnhancedArticulated.inl", "bool idPhysics_AF::EvaluateContactsEnhanced( float timeStep )"),
        ("physics/EnhancedRigidBody.inl", "bool idPhysics_RigidBody::EvaluateEnhanced( int timeStepMSec, int endTimeMSec )"),
    )
    for relative, signature in caches:
        evaluate = source_body(relative, signature)
        require(evaluate, ("cached.id >= Max( 1, otherPhysics->GetNumClipModels() )",), signature)
        reject(evaluate, r"cached\.id\s*>=\s*otherPhysics->GetNumClipModels\(\)", signature,
               "a spline mover reports no clip models but has one; id 0 must stay allowed")


def main() -> None:
    check_vehicle_throttle()
    check_vehicle_flip()
    check_hover_wobble()
    check_vehicle_weapon_spawn()
    check_dark_matter_tick()
    check_enhanced_spline_contacts()
    print("game_retail_parity_contract: ok")


if __name__ == "__main__":
    main()
