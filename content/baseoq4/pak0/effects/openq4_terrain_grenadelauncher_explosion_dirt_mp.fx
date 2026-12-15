// openQ4: multiplayer-tuned dust and dirt explosion for grenades on sand and terrain.
effect effects/openq4_terrain_grenadelauncher_explosion_dirt_mp
{
	size	580

	shake "camerashake"
	{
		duration	0.5,0.5
		attenuateEmitter
		attenuation	200,500
	}
	sound "sound_explode"
	{
		soundShader	"player_rocketlauncher_explode"
	}
	sound "sound_explode2"
	{
		soundShader	"player_rocketlauncher_explode2"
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
	spawner "dirt_fountain"
	{
		count		4,5

		sprite
		{
			duration	0.85,1.25
			material	"gfx/effects/particles_shapes/dirt3"
			gravity		0.4,0.5

			start
			{
				position { line 4,-14,-14,105,14,14 linearSpacing }
				velocity { box 175,-42,-42,320,42,42 }
				size { box 60,60,85,85 }
				tint { line 0.74,0.62,0.44,0.48,0.39,0.26 }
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
				size { box 125,125,170,170 }
				fade { point 0.88 }
			}
		}
	}
	spawner "ground_dust_ring"
	{
		detail		0.5
		count		18,18
		locked

		oriented
		{
			duration	0.6,0.85
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 4,-22,-22,4,22,22 surface }
				velocity { box 90,0,0,205,0,0 }
				size { point 28,28 }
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
				size { point 100,100 }
				fade { point 0.82 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.03,0.03
		count		12,15

		sprite
		{
			duration	0.85,1.35
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.95

			start
			{
				position { sphere 2,-18,-18,20,18,18 }
				velocity { box 210,-190,-190,480,190,190 }
				size { line 2.2,2.2,7.0,7.0 }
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
			duration	0.26,0.32
			material	"gfx/effects/fire/fire3a"

			start
			{
				position { line 2,0,0,50,0,0 linearSpacing }
				velocity { box 95,0,0,150,0,0 }
				size { box 55,55,70,70 }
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
