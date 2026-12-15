// openQ4: lightweight multiplayer continuous dust and dirt impact for lightning gun on sand and terrain.
effect effects/openq4_terrain_lightninggun_impact_dirt_mp
{
	size	80

	emitter "dust_kickup"
	{
		duration	1,1
		count		18,18

		sprite
		{
			duration	0.5,0.8
			persist
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.04,0.06

			start
			{
				position { cylinder 2,-4,-4,5,4,4 }
				velocity { box 20,-18,-18,55,18,18 }
				acceleration { point -20,0,0 }
				size { line 7,7,11,11 }
				tint { line 0.8,0.69,0.53,0.62,0.52,0.39 }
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
				size { line 22,22,32,32 }
				fade { point 0.95 }
			}
		}
	}
	emitter "dirt_specks"
	{
		detail		0.5
		duration	1,1
		count		20,20

		sprite
		{
			duration	0.35,0.55
			persist
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 2,0,0 }
				velocity { box 60,-55,-55,150,55,55 }
				size { line 0.6,0.6,2.0,2.0 }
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
		count		24,24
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
				length { box 10,0,0,36,0,0 }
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
				size { line 18,18,26,26 }
				tint { point 0.55,0.78,1 }
				rotate { box 0,0,0,0,0,1 }
			}
		}
	}
}
