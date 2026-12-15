// openQ4: dust and dirt impact variant for blaster bolts on sand and terrain.
effect effects/openq4_terrain_blaster_impact_dirt
{
	size	128

	sound "sound"
	{
		soundShader	"effects_blaster_hit01"
	}
	decal "wall_mark"
	{
		decal
		{
			duration	0.002,0.002
			material	"gfx/effects/decals/blaster_wall_mark3"

			start
			{
				size { point 12,12 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_spray"
	{
		count		3,4

		sprite
		{
			duration	0.4,0.65
			material	"gfx/effects/particles_shapes/dirt"
			gravity		0.55,0.65

			start
			{
				position { point 1,0,0 }
				velocity { box 75,-35,-35,155,35,35 }
				size { line 7,7,12,12 }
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
				size { line 18,18,28,28 }
				fade { point 0.92 }
			}
		}
	}
	spawner "dust_puff"
	{
		start		0.03,0.04
		count		4,6

		sprite
		{
			duration	0.8,1.3
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { line 1,0,0,14,0,0 }
				velocity { box 16,-12,-12,55,12,12 }
				acceleration { point -20,0,0 }
				size { line 8,8,12,12 }
				tint { line 0.8,0.69,0.52,0.62,0.52,0.38 }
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
				size { box 30,30,44,44 }
				fade { point 0.85 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.02,0.02
		count		5,8

		sprite
		{
			duration	0.45,0.75
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 100,-55,-55,210,55,55 }
				size { line 0.5,0.5,2.2,2.2 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	spawner "impact_flash"
	{
		count		1,1

		sprite
		{
			duration	0.12,0.12
			blend	add
			material	"gfx/effects/weapons/flash_green"
			generatedNormal

			start
			{
				position { point 2,0,0 }
				size { point 12,12 }
			}

			motion
			{
				fade { envelope "exp_x2" }
			}
		}
	}
	spawner "side_impact_streaks"
	{
		count		4,6
		locked

		line
		{
			duration	0.09,0.09
			blend	add
			material	"gfx/effects/weapons/blaster_flyflipped"
			generatedOriginNormal
			flipNormal

			start
			{
				position { cylinder -0.2,-0.3,-0.3,-0.2,0.3,0.3 surface }
				size { point 2.5 }
				length { box 10,0,0,14,0,0 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
}
