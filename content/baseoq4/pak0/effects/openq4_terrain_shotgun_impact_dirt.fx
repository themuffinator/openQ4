// openQ4: dust and dirt impact variant for shotgun pellets on sand and terrain.
// Sized per pellet so a full spread blooms cleanly without heavy overdraw.
effect effects/openq4_terrain_shotgun_impact_dirt
{
	size	140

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
				size { box 3,3,4.5,4.5 }
				fade { point 0.6 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_jet"
	{
		detail		0.5
		count		2,2

		line
		{
			duration	0.22,0.38
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			gravity		0.5,0.6

			start
			{
				position { point 1,0,0 }
				velocity { box 30,-16,-16,65,16,16 }
				size { box 4,8 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
				fade { point 0 }
				length { box 18,0,0,34,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.85 }
				length { box 30,0,0,50,0,0 }
			}
		}
	}
	spawner "sand_spray"
	{
		count		2,3

		sprite
		{
			duration	0.4,0.68
			material	"gfx/effects/particles_shapes/dirt"
			gravity		0.6,0.75

			start
			{
				position { point 1,0,0 }
				velocity { box 80,-40,-40,165,40,40 }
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
				fade { point 0.82 }
			}
		}
	}
	spawner "dust_puff"
	{
		count		3,4

		sprite
		{
			duration	0.8,1.25
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { line 1,0,0,12,0,0 }
				velocity { box 16,-12,-12,48,12,12 }
				acceleration { point -20,0,0 }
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
				size { box 28,28,44,44 }
				fade { point 0.72 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		4,6

		sprite
		{
			duration	0.45,0.75
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 95,-55,-55,225,55,55 }
				size { line 0.6,0.6,2.4,2.4 }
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
