// openQ4: lightweight multiplayer dust and dirt impact for machinegun hits on sand and terrain.
effect effects/openq4_terrain_machinegun_impact_dirt_mp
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
				size { box 5,5,8,8 }
				fade { point 0.65 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_jet"
	{
		count		3,4

		line
		{
			duration	0.2,0.36
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			gravity		0.45,0.55

			start
			{
				position { point 1,0,0 }
				velocity { box 38,-16,-16,78,16,16 }
				size { box 7,11 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
				fade { point 0 }
				length { box 24,0,0,46,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.9 }
				length { box 38,0,0,62,0,0 }
			}
		}
	}
	spawner "dust_puff"
	{
		count		4,5

		sprite
		{
			duration	0.6,0.9
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.04,0.06

			start
			{
				position { line 2,0,0,16,0,0 }
				velocity { box 20,-14,-14,62,14,14 }
				acceleration { point -24,0,0 }
				size { line 12,12,18,18 }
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
				size { box 34,34,52,52 }
				fade { point 0.78 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		5,8

		sprite
		{
			duration	0.45,0.65
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 120,-65,-65,230,65,65 }
				size { line 0.9,0.9,2.8,2.8 }
				tint { line 0.56,0.46,0.32,0.3,0.24,0.16 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
}
