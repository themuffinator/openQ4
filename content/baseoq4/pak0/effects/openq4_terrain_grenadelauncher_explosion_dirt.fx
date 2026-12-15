// openQ4: dust and dirt explosion variant for grenade impacts and detonations on sand and terrain.
effect effects/openq4_terrain_grenadelauncher_explosion_dirt
{
	size	800

	shake "camerashake"
	{
		duration	0.7,0.7
		attenuateEmitter
		attenuation	200,600
	}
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
	spawner "dirt_fountain"
	{
		count		8,10

		sprite
		{
			duration	1.6,2.5
			material	"gfx/effects/particles_shapes/dirt3"
			gravity		0.32,0.45

			start
			{
				position { line 6,-18,-18,155,18,18 linearSpacing }
				velocity { box 230,-60,-60,440,60,60 }
				size { box 80,80,120,120 }
				tint { line 0.72,0.6,0.42,0.46,0.37,0.25 }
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
				size { box 180,180,260,260 }
				tint { point 0.4,0.32,0.22 }
				fade { point 0.96 }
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
			gravity		0.55,0.65

			start
			{
				position { sphere 2,-14,-14,20,14,14 }
				velocity { box 150,-95,-95,310,95,95 }
				size { box 32,56 }
				tint { line 0.76,0.65,0.48,0.52,0.42,0.29 }
				fade { point 0 }
				length { box 130,0,0,220,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.95 }
				length { box 200,0,0,320,0,0 }
			}
		}
	}
	spawner "ground_dust_ring"
	{
		detail		0.5
		count		34,34
		locked

		oriented
		{
			duration	1.0,1.35
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 4,-28,-28,4,28,28 surface }
				velocity { box 110,0,0,265,0,0 }
				size { point 44,44 }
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
				size { point 160,160 }
				tint { point 0.52,0.44,0.31 }
				fade { point 0.92 }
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
			duration	2.0,3.2
			material	"gfx/effects/smoke/cloud_alpha3"
			gravity		0.03,0.06

			start
			{
				position { sphere 10,-95,-95,140,95,95 }
				velocity { box 40,-65,-65,125,65,65 }
				size { line 115,115,170,170 }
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
				size { line 230,230,320,320 }
				tint { point 0.5,0.42,0.3 }
				fade { point 0.84 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		22,28

		sprite
		{
			duration	1.5,2.5
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.95

			start
			{
				position { sphere 2,-24,-24,28,24,24 }
				velocity { box 280,-250,-250,650,250,250 }
				size { line 3.4,3.4,11.0,11.0 }
				tint { line 0.58,0.47,0.33,0.26,0.2,0.14 }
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
	spawner "column_fire"
	{
		count		4,4

		sprite
		{
			duration	0.3,0.38
			material	"gfx/effects/fire/fire3a"

			start
			{
				position { line 0,0,0,85,0,0 linearSpacing }
				velocity { box 145,0,0,230,0,0 }
				angle { box 0,0,0,1,1,1 }
				size { box 80,80,100,100 }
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
				size { box 155,155,190,190 }
				angle { box -1,-1,-1,1,1,1 relative }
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
				size { line 200,200,245,245 }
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
				size { point 310,310 }
			}
		}
	}
}
