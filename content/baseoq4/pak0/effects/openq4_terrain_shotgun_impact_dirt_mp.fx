// openQ4: lightweight multiplayer dust and dirt impact for shotgun pellets on sand and terrain.
effect effects/openq4_terrain_shotgun_impact_dirt_mp
{
	size	96

	sound "sound"
	{
		soundShader	"effects_bulletimpact_absorb"
		volume		-6,-6
	}
	decal "mark"
	{
		decal
		{
			duration	0.002,0.002
			material	"textures/decals/bullethole_multiply"

			start
			{
				size { box 2,2,3.5,3.5 }
				fade { point 0.95 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dust_puff"
	{
		count		2,2

		sprite
		{
			duration	0.45,0.7
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.04,0.06

			start
			{
				position { point 1,0,0 }
				velocity { box 14,-10,-10,42,10,10 }
				acceleration { point -20,0,0 }
				size { line 5,5,8,8 }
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
				size { box 18,18,28,28 }
				fade { point 0.92 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		2,3

		sprite
		{
			duration	0.35,0.55
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 80,-45,-45,180,45,45 }
				size { line 0.4,0.4,1.6,1.6 }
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
