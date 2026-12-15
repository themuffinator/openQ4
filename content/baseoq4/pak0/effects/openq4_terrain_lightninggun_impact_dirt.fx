// openQ4: continuous dust and dirt impact variant for lightning gun hits on sand and terrain.
effect effects/openq4_terrain_lightninggun_impact_dirt
{
	size	96

	emitter "dust_kickup"
	{
		duration	1,1
		count		26,26

		sprite
		{
			duration	0.8,1.25
			persist
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { cylinder 2,-5,-5,6,5,5 }
				velocity { box 24,-22,-22,70,22,22 }
				acceleration { point -20,0,0 }
				size { line 8,8,14,14 }
				tint { line 0.8,0.69,0.53,0.62,0.52,0.39 }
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
				size { line 28,28,44,44 }
				fade { point 0.85 }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	emitter "dirt_specks"
	{
		detail		0.5
		duration	1,1
		count		35,35

		sprite
		{
			duration	0.4,0.7
			persist
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 2,0,0 }
				velocity { box 70,-65,-65,180,65,65 }
				size { line 0.6,0.6,2.4,2.4 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	emitter "end_electricity"
	{
		duration	1,1
		count		30,30
		locked

		electricity
		{
			duration	0.05,0.05
			blend	add
			fork	0
			jitterRate	0
			jitterSize	3,7,7
			jitterTable	"halfsintable"
			material	"gfx/effects/weapons/lgun_smallbolt"
			generatedOriginNormal
			flipNormal

			start
			{
				position { cylinder -0.1,0.35,0.35,-0.1,-0.35,-0.35 }
				size { box 7,8 }
				offset { box 5,-5,-5,5,5,5 }
				length { box 10,0,0,40,0,0 }
			}

			motion
			{
				fade { envelope "linear_flicker" }
			}
		}
	}
	emitter "end_sprite_oriented"
	{
		detail		0.5
		duration	1,1
		count		10,10
		locked

		oriented
		{
			duration	0.1,0.1
			material	"gfx/effects/energy_sparks/spark_blue"

			start
			{
				position { point 1,0,0 }
				size { line 20,20,30,30 }
				tint { point 0.55,0.78,1 }
				rotate { box 0,0,0,0,0,1 }
			}
		}
	}
	emitter "side_impact_streaks"
	{
		detail		0.5
		duration	1,1
		count		35,35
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
				size { box 4,6 }
				tint { point 0.55,0.78,1 }
				length { box 14,0,0,18,0,0 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
}
