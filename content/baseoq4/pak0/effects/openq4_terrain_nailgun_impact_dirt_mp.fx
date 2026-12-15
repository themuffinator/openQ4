// openQ4: lightweight multiplayer dust and dirt impact for nailgun spikes on sand and terrain.
effect effects/openq4_terrain_nailgun_impact_dirt_mp
{
	size	140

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
				size { box 7,7,10,10 }
				fade { point 0.85 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_jet"
	{
		count		2,3

		line
		{
			duration	0.2,0.34
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			gravity		0.5,0.55

			start
			{
				position { point 1,0,0 }
				velocity { box 35,-16,-16,75,16,16 }
				size { box 6,10 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
				fade { point 0 }
				length { box 26,0,0,46,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.94 }
				length { box 38,0,0,60,0,0 }
			}
		}
	}
	spawner "dust_puff"
	{
		start		0.03,0.03
		count		3,5

		sprite
		{
			duration	0.6,0.9
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.04,0.06

			start
			{
				position { line 1,0,0,15,0,0 }
				velocity { box 18,-14,-14,60,14,14 }
				acceleration { point -24,0,0 }
				size { line 9,9,14,14 }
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
				fade { point 0.82 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.02,0.02
		count		5,7

		sprite
		{
			duration	0.45,0.65
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 120,-65,-65,240,65,65 }
				size { line 0.8,0.8,2.6,2.6 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
}
