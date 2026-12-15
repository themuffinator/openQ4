// openQ4: dust and dirt impact variant for nailgun spikes on sand and terrain.
effect effects/openq4_terrain_nailgun_impact_dirt
{
	size	200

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
				size { box 8,8,12,12 }
				fade { point 0.88 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_column"
	{
		count		3,4

		sprite
		{
			duration	0.45,0.75
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.45,0.6

			start
			{
				position { line 1,0,0,18,0,0 }
				velocity { box 100,-30,-30,190,30,30 }
				size { line 12,12,18,18 }
				tint { line 0.74,0.62,0.44,0.48,0.39,0.26 }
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
				size { line 34,34,48,48 }
				fade { point 0.92 }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	spawner "dirt_jet"
	{
		detail		0.5
		count		3,4

		line
		{
			duration	0.25,0.45
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			gravity		0.5,0.55

			start
			{
				position { point 1,0,0 }
				velocity { box 40,-20,-20,90,20,20 }
				size { box 7,12 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
				fade { point 0 }
				length { box 32,0,0,58,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.95 }
				length { box 48,0,0,78,0,0 }
			}
		}
	}
	spawner "dust_puff"
	{
		start		0.04,0.05
		count		6,8

		sprite
		{
			duration	1.0,1.6
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { line 1,0,0,22,0,0 }
				velocity { box 20,-18,-18,80,18,18 }
				acceleration { point -28,0,0 }
				size { line 10,10,16,16 }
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
				size { box 42,42,68,68 }
				fade { point 0.88 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.03,0.03
		count		9,14

		sprite
		{
			duration	0.6,0.95
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 140,-85,-85,310,85,85 }
				size { line 0.8,0.8,3.2,3.2 }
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
				rotate { box -0.6,0.6 relative }
			}
		}
	}
	spawner "dirt_clods_physics"
	{
		detail		0.75
		start		0.03,0.03
		count		2,3

		sprite
		{
			duration	2.2,2.8
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.85

			start
			{
				position { point 1,0,0 }
				velocity { box 120,-70,-70,260,70,70 }
				size { line 1.2,1.2,3.0,3.0 }
				tint { line 0.42,0.34,0.23,0.22,0.18,0.12 }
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
	spawner "impact_flash"
	{
		detail		0.5
		count		1,1

		sprite
		{
			duration	0.07,0.07
			blend	add
			material	"gfx/effects/weapons/flash"
			generatedNormal

			start
			{
				position { point 1,0,0 }
				size { point 10,10 }
				tint { point 0.85,0.65,0.4 }
				fade { point 0.92 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
}
