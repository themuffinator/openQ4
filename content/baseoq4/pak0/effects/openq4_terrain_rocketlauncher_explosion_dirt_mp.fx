// openQ4: multiplayer-tuned dust and dirt explosion for rocket impacts on sand and terrain.
// Keeps competitive visibility sharp with shorter dust hang-time while reading clearly as sand/dirt.
effect effects/openq4_terrain_rocketlauncher_explosion_dirt_mp
{
	size	580

	sound "sound_explode"
	{
		soundShader	"player_rocketlauncher_explode"
	}
	sound "sound_explode2"
	{
		soundShader	"player_rocketlauncher_explode2"
	}
	shake "camerashake"
	{
		duration	0.5,0.5
		attenuateEmitter
		attenuation	200,500
	}
	decal "scorch"
	{
		decal
		{
			duration	0.002,0.002
			material	"textures/decals/rocketburn"

			start
			{
				size { point 50,50 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_geyser"
	{
		count		5,6

		sprite
		{
			duration	0.85,1.25
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.4,0.5

			start
			{
				position { line 4,-14,-14,105,14,14 linearSpacing }
				velocity { box 180,-40,-40,330,40,40 }
				size { box 65,65,92,92 }
				tint { line 0.74,0.62,0.44,0.5,0.4,0.28 }
				fade { point 0 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "pop_fade" }
			}

			end
			{
				size { box 130,130,185,185 }
				fade { point 0.85 }
			}
		}
	}
	spawner "ground_dust_ring"
	{
		detail		0.5
		count		20,20
		locked

		oriented
		{
			duration	0.65,0.9
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 4,-22,-22,4,22,22 surface }
				velocity { box 95,0,0,215,0,0 }
				size { point 36,36 }
				tint { line 0.8,0.69,0.52,0.62,0.52,0.38 }
				fade { point 0 }
				rotate { box 0,0,0,0,0,1 }
			}

			motion
			{
				size { envelope "convexfade" }
				fade { envelope "pop_fade" }
			}

			end
			{
				size { point 120,120 }
				fade { point 0.78 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		14,18

		sprite
		{
			duration	0.85,1.35
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.95

			start
			{
				position { sphere 2,-18,-18,20,18,18 }
				velocity { box 220,-195,-195,500,195,195 }
				size { line 2.6,2.6,8.0,8.0 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	spawner "fire_core"
	{
		count		3,3

		sprite
		{
			duration	0.28,0.34
			material	"gfx/effects/fire/fire3a"

			start
			{
				position { line 2,0,0,42,0,0 linearSpacing }
				velocity { box 75,0,0,120,0,0 }
				size { box 50,50,65,65 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "linear" }
			}

			end
			{
				size { box 120,120,145,145 }
			}
		}
	}
	spawner "flash"
	{
		count		1,1

		sprite
		{
			duration	0.18,0.18
			blend	add
			material	"gfx/effects/weapons/flash"
			generatedNormal

			start
			{
				position { point 4,0,0 }
				size { line 170,170,205,205 }
				tint { point 1,0.88,0.62 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "exp_x2" }
			}

			end
			{
				size { point 250,250 }
			}
		}
	}
}
