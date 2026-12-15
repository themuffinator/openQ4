// openQ4: dust and dirt impact variant for hyperblaster bolts on sand and terrain.
effect effects/openq4_terrain_hyperblaster_impact_dirt
{
	size	160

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
	spawner "dirt_jet"
	{
		detail		0.5
		count		2,3

		line
		{
			duration	0.22,0.4
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			gravity		0.45,0.55

			start
			{
				position { point 1,0,0 }
				velocity { box 30,-15,-15,70,15,15 }
				size { box 5,8 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
				fade { point 0 }
				length { box 24,0,0,42,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.95 }
				length { box 36,0,0,58,0,0 }
			}
		}
	}
	spawner "sand_spray"
	{
		count		3,5

		sprite
		{
			duration	0.4,0.7
			material	"gfx/effects/particles_shapes/dirt"
			gravity		0.55,0.7

			start
			{
				position { point 1,0,0 }
				velocity { box 85,-40,-40,175,40,40 }
				size { line 8,8,13,13 }
				tint { line 0.72,0.6,0.42,0.48,0.39,0.26 }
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
				size { line 20,20,30,30 }
				fade { point 0.92 }
			}
		}
	}
	spawner "dust_puff"
	{
		start		0.03,0.04
		count		5,7

		sprite
		{
			duration	0.85,1.35
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { line 1,0,0,16,0,0 }
				velocity { box 18,-12,-12,60,12,12 }
				acceleration { point -22,0,0 }
				size { line 8,8,13,13 }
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
				size { box 34,34,50,50 }
				fade { point 0.86 }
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
				velocity { box 100,-55,-55,240,55,55 }
				size { line 0.5,0.5,2.4,2.4 }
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
		count		5,7
		locked

		line
		{
			duration	0.1,0.1
			blend	add
			material	"gfx/effects/weapons/blaster_flyflipped"
			generatedOriginNormal
			flipNormal

			start
			{
				position { cylinder -0.2,-0.3,-0.3,-0.2,0.3,0.3 surface }
				size { point 3 }
				length { box 11,0,0,15,0,0 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	spawner "heat_mark"
	{
		detail		0.5
		count		1,1

		oriented
		{
			duration	0.2,0.2
			blend	add
			material	"gfx/effects/energy_sparks/launch_flash3"

			start
			{
				position { point 0.15,0,0 }
				tint { point 0.94,0.44,0.06 }
				rotate { box 0,0,0,0,0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "linear" }
			}

			end
			{
				size { point 42,42 }
			}
		}
	}
}
