// openQ4: dust and dirt impact variant for charged blaster bolts on sand and terrain.
effect effects/openq4_terrain_blaster_charged_impact_dirt
{
	size	220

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
				size { point 24,24 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dust_ring"
	{
		detail		0.5
		count		18,18

		sprite
		{
			duration	0.45,0.65
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.05,0.05
			generatedOriginNormal

			start
			{
				position { cylinder 0.5,-8,-8,0.5,8,8 surface }
				velocity { box 110,0,0,220,0,0 }
				size { point 12,12 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
				fade { point 0 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "pop_fade" }
				rotate { envelope "linear" }
			}

			end
			{
				size { point 52,52 }
				fade { point 0.85 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_geyser"
	{
		count		4,5

		sprite
		{
			duration	0.5,0.85
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.45,0.6

			start
			{
				position { line 1,0,0,22,0,0 }
				velocity { box 120,-35,-35,230,35,35 }
				size { line 14,14,22,22 }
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
				size { line 44,44,64,64 }
				fade { point 0.92 }
			}
		}
	}
	spawner "dust_plume"
	{
		start		0.05,0.05
		count		6,8

		sprite
		{
			duration	1.0,1.5
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { line 2,0,0,26,0,0 }
				velocity { box 24,-18,-18,85,18,18 }
				acceleration { point -28,0,0 }
				size { line 12,12,20,20 }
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
				size { box 48,48,74,74 }
				fade { point 0.88 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.02,0.02
		count		8,12

		sprite
		{
			duration	0.55,0.9
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 130,-80,-80,300,80,80 }
				size { line 0.8,0.8,3.2,3.2 }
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
			duration	0.14,0.14
			blend	add
			material	"gfx/effects/energy_sparks/spark_blue"
			generatedNormal

			start
			{
				position { point 2,0,0 }
				size { point 36,36 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	spawner "side_impact_streaks"
	{
		count		4,6
		locked

		line
		{
			duration	0.1,0.1
			blend	add
			material	"gfx/effects/weapons/blaster_impact3"
			generatedOriginNormal
			flipNormal

			start
			{
				position { cylinder -0.2,-0.3,-0.3,-0.2,0.3,0.3 surface }
				size { point 7 }
				length { box 10,0,0,20,0,0 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
}
