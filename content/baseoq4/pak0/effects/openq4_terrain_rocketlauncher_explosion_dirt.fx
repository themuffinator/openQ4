// openQ4: dust and dirt explosion variant for rocket impacts and detonations on sand and terrain.
effect effects/openq4_terrain_rocketlauncher_explosion_dirt
{
	size	780

	sound "sound_explode"
	{
		soundShader	"player_rocketlauncher_explode"
	}
	sound "sound_explode2"
	{
		soundShader	"player_rocketlauncher_explode2"
	}
	sound "sound_dirt_debris"
	{
		soundShader	"effects_explosion_rock"
	}
	shake "camerashake"
	{
		duration	0.7,0.7
		attenuateEmitter
		attenuation	200,600
	}
	decal "scorch"
	{
		decal
		{
			duration	0.002,0.002
			material	"textures/decals/rocketburn"

			start
			{
				size { point 60,60 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_geyser"
	{
		count		8,9

		sprite
		{
			duration	1.5,2.4
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.3,0.42

			start
			{
				position { line 6,-18,-18,145,18,18 linearSpacing }
				velocity { box 200,-50,-50,390,50,50 }
				size { box 75,75,110,110 }
				tint { line 0.74,0.62,0.44,0.48,0.39,0.26 }
				fade { point 0 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "linear" }
				fade { envelope "pop_fade" }
				rotate { envelope "linear" }
			}

			end
			{
				size { box 170,170,245,245 }
				tint { point 0.42,0.34,0.23 }
				fade { point 0.95 }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	spawner "dirt_streaks"
	{
		detail		0.5
		count		6,8

		line
		{
			duration	0.38,0.7
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			gravity		0.5,0.6

			start
			{
				position { sphere 2,-14,-14,20,14,14 }
				velocity { box 140,-90,-90,290,90,90 }
				size { box 30,54 }
				tint { line 0.76,0.65,0.48,0.52,0.42,0.29 }
				fade { point 0 }
				length { box 125,0,0,210,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.95 }
				length { box 190,0,0,300,0,0 }
			}
		}
	}
	spawner "ground_dust_ring"
	{
		detail		0.5
		count		32,32
		locked

		oriented
		{
			duration	1.0,1.35
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 4,-26,-26,4,26,26 surface }
				velocity { box 105,0,0,255,0,0 }
				size { point 42,42 }
				tint { line 0.8,0.69,0.52,0.62,0.52,0.38 }
				fade { point 0 }
				rotate { box 0,0,0,0,0,1 }
			}

			motion
			{
				size { envelope "convexfade" }
				tint { envelope "linear" }
				fade { envelope "pop_fade" }
				rotate { envelope "linear" }
			}

			end
			{
				size { point 155,155 }
				tint { point 0.54,0.45,0.32 }
				fade { point 0.9 }
				rotate { box 0,0,-0.08,0,0,0.08 relative }
			}
		}
	}
	spawner "sand_billow"
	{
		start		0.1,0.18
		count		10,12

		sprite
		{
			duration	2.0,3.1
			material	"gfx/effects/smoke/cloud_alpha3"
			gravity		0.03,0.05

			start
			{
				position { sphere 10,-90,-90,125,90,90 }
				velocity { box 35,-60,-60,115,60,60 }
				size { line 110,110,160,160 }
				tint { line 0.82,0.71,0.54,0.64,0.54,0.4 }
				fade { point 0 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "linear" }
				fade { envelope "pop_fade" }
				rotate { envelope "linear" }
			}

			end
			{
				size { line 220,220,310,310 }
				tint { point 0.52,0.44,0.31 }
				fade { point 0.82 }
				rotate { box -0.22,0.22 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		20,26

		sprite
		{
			duration	1.5,2.4
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.95

			start
			{
				position { sphere 2,-22,-22,26,22,22 }
				velocity { box 260,-230,-230,600,230,230 }
				size { line 3.2,3.2,10.5,10.5 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				rotate { box -0.7,0.7 relative }
			}

			impact
			{
				bounce	0.22
			}
		}
	}
	spawner "fire_core"
	{
		count		4,4

		sprite
		{
			duration	0.34,0.42
			material	"gfx/effects/fire/fire3a"

			start
			{
				position { line 2,0,0,55,0,0 linearSpacing }
				velocity { box 85,0,0,140,0,0 }
				angle { box 0,0,0,1,1,1 }
				size { box 55,55,70,70 }
				offset { box -2,-2,-2,2,2,2 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "exp_x2" }
				fade { envelope "linear" }
				angle { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				size { box 135,135,165,165 }
				angle { box -1,-1,-1,1,1,1 relative }
				rotate { box -0.15,0.15 relative }
			}
		}
	}
	spawner "fire_base"
	{
		count		4,4

		sprite
		{
			duration	0.28,0.36
			material	"gfx/effects/fire/fire1a"

			start
			{
				position { sphere 4,-26,-26,40,26,26 }
				velocity { box 55,-45,-45,110,45,45 }
				size { box 60,60,82,82 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				size { box 135,135,170,170 }
				rotate { box -0.15,0.15 relative }
			}
		}
	}
	spawner "flash"
	{
		count		1,1

		sprite
		{
			duration	0.22,0.22
			blend	add
			material	"gfx/effects/weapons/flash"
			generatedNormal

			start
			{
				position { point 4,0,0 }
				size { line 190,190,230,230 }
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
				size { point 290,290 }
			}
		}
	}
	spawner "embers"
	{
		detail		0.5
		start		0.08,0.12
		count		10,12

		sprite
		{
			duration	0.45,0.85
			blend	add
			material	"gfx/effects/energy_sparks/spark3"

			start
			{
				position { sphere 4,-65,-65,80,65,65 }
				velocity { box 30,-45,-45,110,45,45 }
				size { line 0.8,0.8,2.8,2.8 }
				tint { line 1,0.72,0.3,1,0.95,0.8 }
			}

			motion
			{
				fade { envelope "linear_flicker" }
			}
		}
	}
}
