// openQ4: dust and dirt explosion variant for barrels and surface explosions on sand and terrain.
effect effects/openq4_terrain_barrel_explosion_dirt
{
	size	760

	sound "sound_explode"
	{
		soundShader	"effects_barrel_explode"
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
			material	"gfx/effects/decals/explosion_impact2"

			start
			{
				size { point 80,80 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_geyser"
	{
		count		7,8

		sprite
		{
			duration	1.5,2.4
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.32,0.44

			start
			{
				position { line 6,-18,-18,150,18,18 linearSpacing }
				velocity { box 190,-55,-55,390,55,55 }
				size { box 70,70,105,105 }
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
				size { box 160,160,235,235 }
				tint { point 0.22,0.18,0.12 }
				fade { point 0.95 }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	spawner "ground_dust_ring"
	{
		detail		0.5
		count		30,30
		locked

		oriented
		{
			duration	0.95,1.3
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 4,-26,-26,4,26,26 surface }
				velocity { box 105,0,0,245,0,0 }
				size { point 36,36 }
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
				size { point 140,140 }
				tint { point 0.38,0.32,0.22 }
				fade { point 0.92 }
				rotate { box 0,0,-0.08,0,0,0.08 relative }
			}
		}
	}
	spawner "sand_billow"
	{
		start		0.2,0.3
		count		9,11

		sprite
		{
			duration	1.9,3.0
			material	"gfx/effects/smoke/cloud_alpha3"
			gravity		0.02,0.05

			start
			{
				position { sphere 12,-95,-95,135,95,95 }
				velocity { box 35,-55,-55,105,55,55 }
				size { line 105,105,155,155 }
				tint { line 0.8,0.69,0.52,0.62,0.52,0.38 }
				fade { point 0 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "linear" }
				fade { envelope "cosine" }
				rotate { envelope "linear" }
			}

			end
			{
				size { line 210,210,295,295 }
				tint { point 0.32,0.26,0.19 }
				fade { point 0.82 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.04,0.06
		count		18,24

		sprite
		{
			duration	1.4,2.4
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.95

			start
			{
				position { sphere 2,-24,-24,26,24,24 }
				velocity { box 240,-240,-240,600,240,240 }
				size { line 2.8,2.8,9.5,9.5 }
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
	spawner "column_fire"
	{
		count		8,8

		sprite
		{
			duration	0.25,0.5
			material	"gfx/effects/fire/fire1a"

			start
			{
				position { line -20,0,0,65,0,0 linearSpacing }
				velocity { box 30,-160,-160,120,160,160 }
				angle { box 0,0,0,1,1,1 }
				size { box 75,75,100,100 }
				offset { box -2,-2,-2,2,2,2 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "linear" }
				fade { envelope "linear" }
				angle { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				size { box 140,140,175,175 }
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
				position { point 6,0,0 }
				size { line 210,210,250,250 }
				tint { point 1,0.86,0.58 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "exp_x2" }
			}

			end
			{
				size { point 320,320 }
			}
		}
	}
	spawner "sparks"
	{
		detail		0.5
		count		12,15

		sprite
		{
			duration	0.4,0.65
			blend	add
			material	"gfx/effects/energy_sparks/spark3"

			start
			{
				velocity { box 100,-150,-150,420,150,150 }
				angle { box 0,0,0,0.28,0.28,0.28 }
				acceleration { point -450,0,0 }
				size { line 0.8,0.8,3.8,3.8 }
				tint { line 1,0.72,0.31,1,1,1 }
				offset { box -10,-10,-10,10,10,10 }
			}

			motion
			{
				fade { envelope "linear_flicker" }
				angle { envelope "linear" }
			}

			end
			{
				angle { box 0.28,0.28,0.28,0.56,0.56,0.56 relative }
			}
		}
	}
}
