// openQ4: continuous dust and dirt impact variant for gauntlet grinding into sand and terrain.
effect effects/openq4_terrain_gauntlet_impact_dirt
{
	size	110

	sound "sound"
	{
		soundShader	"effects_bulletimpact_absorb"
	}
	emitter "dust_churn"
	{
		duration	0.25,0.25
		count		8,10

		sprite
		{
			duration	0.85,1.35
			persist
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.05,0.08

			start
			{
				position { sphere 1,-4,-4,4,4,4 }
				velocity { box 18,-25,-25,75,25,25 }
				acceleration { point -20,0,0 }
				size { line 6,6,11,11 }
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
				size { line 26,26,42,42 }
				fade { point 0.85 }
				rotate { box -0.3,0.3 relative }
			}
		}
	}
	emitter "dirt_spray"
	{
		duration	1,1
		count		35,35

		sprite
		{
			duration	0.45,0.75
			persist
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.75,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 70,-120,-120,220,120,120 }
				size { line 0.8,0.8,2.8,2.8 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	emitter "sand_clods"
	{
		detail		0.5
		duration	1,1
		count		18,18

		sprite
		{
			duration	0.4,0.65
			persist
			material	"gfx/effects/particles_shapes/dirt"
			gravity		0.6,0.75

			start
			{
				position { point 1,0,0 }
				velocity { box 60,-75,-75,160,75,75 }
				size { line 6,6,10,10 }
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
				size { line 16,16,24,24 }
				fade { point 0.88 }
			}
		}
	}
	emitter "flint_sparks"
	{
		detail		0.5
		duration	1,1
		count		8,8

		sprite
		{
			duration	0.25,0.4
			persist
			material	"gfx/effects/particles_shapes/blank"
			gravity		0.6,1
			trailType	motion
			trailTime	0.07,0.07
			trailCount	3,3

			start
			{
				velocity { box 50,-110,-110,200,110,110 }
				size { box 0.8,0.8,1.5,1.5 }
				tint { point 0.91,0.82,0.62 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "linear" }
			}

			end
			{
				size { point 0.4,0.4 }
				tint { point 0.85,0.5,0.25 }
			}
		}
	}
}
