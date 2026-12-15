// openQ4: dust and dirt impact variant for machinegun hits on sand and terrain.
effect effects/openq4_terrain_machinegun_impact_dirt
{
	size	180

	sound "sound"
	{
		soundShader	"effects_bulletimpact_absorb"
	}
	decal "mark"
	{
		decal
		{
			duration	0.002,0.002
			material	"textures/decals/bullethole_multiply"

			start
			{
				size { box 6,6,9,9 }
				fade { point 0.7 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_jet"
	{
		count		4,5

		line
		{
			duration	0.26,0.46
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			gravity		0.45,0.55

			start
			{
				position { point 1,0,0 }
				velocity { box 45,-20,-20,90,20,20 }
				size { box 8,14 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
				fade { point 0 }
				length { box 28,0,0,54,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.95 }
				length { box 46,0,0,76,0,0 }
			}
		}
	}
	spawner "sand_spray"
	{
		count		5,7

		sprite
		{
			duration	0.5,0.85
			material	"gfx/effects/particles_shapes/dirt"
			gravity		0.5,0.68

			start
			{
				position { sphere 1,-4,-4,5,4,4 }
				velocity { box 100,-50,-50,210,50,50 }
				size { line 12,12,20,20 }
				tint { line 0.72,0.6,0.42,0.48,0.39,0.26 }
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
				fade { point 0.9 }
				rotate { box -0.35,0.35 relative }
			}
		}
	}
	spawner "dust_puff"
	{
		count		6,8

		sprite
		{
			duration	0.95,1.5
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { line 2,0,0,22,0,0 }
				velocity { box 24,-18,-18,80,18,18 }
				acceleration { point -28,0,0 }
				size { line 14,14,22,22 }
				tint { line 0.8,0.69,0.52,0.62,0.52,0.38 }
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
				size { box 46,46,72,72 }
				fade { point 0.85 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		10,15

		sprite
		{
			duration	0.55,0.9
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 140,-80,-80,280,80,80 }
				size { line 1.0,1.0,3.4,3.4 }
				tint { line 0.56,0.46,0.32,0.3,0.24,0.16 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				rotate { box -0.6,0.6 relative }
			}
		}
	}
	spawner "dirt_clods_physics"
	{
		detail		0.75
		count		2,3

		sprite
		{
			duration	2.0,2.6
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.85

			start
			{
				position { point 1,0,0 }
				velocity { box 120,-70,-70,250,70,70 }
				size { line 1.4,1.4,3.2,3.2 }
				tint { line 0.52,0.42,0.29,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}

			impact
			{
				bounce	0.25
			}
		}
	}
}
