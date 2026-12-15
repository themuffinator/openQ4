// openQ4: dust and dirt impact variant for railgun slugs on sand and terrain.
effect effects/openq4_terrain_railgun_impact_dirt
{
	size	340

	sound "sound"
	{
		soundShader	"weapon_railgun_impact"
	}
	decal "wall_mark"
	{
		decal
		{
			duration	0.002,0.002
			material	"gfx/effects/decals/railgun_decal"

			start
			{
				size { point 8,8 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_geyser"
	{
		count		5,6

		sprite
		{
			duration	0.65,1.1
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.38,0.52

			start
			{
				position { line 2,0,0,40,0,0 linearSpacing }
				velocity { box 165,-40,-40,310,40,40 }
				size { line 24,24,36,36 }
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
				size { line 72,72,105,105 }
				fade { point 0.94 }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	spawner "dirt_streaks"
	{
		detail		0.5
		count		6,8
		locked

		line
		{
			duration	0.25,0.42
			generatedLine
			material	"gfx/effects/particles_shapes/duststreak_alpha"
			generatedOriginNormal
			flipNormal

			start
			{
				position { cylinder -0.2,-0.3,-0.3,-0.2,0.3,0.3 surface }
				velocity { point 1,0,0 }
				size { box 14,22 }
				tint { line 0.78,0.67,0.5,0.56,0.46,0.32 }
				fade { point 0 }
				length { box 42,0,0,62,0,0 }
			}

			motion
			{
				fade { envelope "pop_fade" }
				length { envelope "linear" }
			}

			end
			{
				fade { point 0.94 }
				length { box 86,0,0,124,0,0 }
			}
		}
	}
	spawner "dust_plume"
	{
		count		9,11

		sprite
		{
			duration	1.15,1.8
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.03,0.05

			start
			{
				position { line 2,0,0,48,0,0 }
				velocity { box 28,-24,-24,135,24,24 }
				acceleration { point -34,0,0 }
				size { line 20,20,30,30 }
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
				size { box 76,76,115,115 }
				fade { point 0.88 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		12,18

		sprite
		{
			duration	0.7,1.1
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 170,-110,-110,440,110,110 }
				size { line 1.6,1.6,5.5,5.5 }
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
		count		2,3

		sprite
		{
			duration	2.4,3.0
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.85

			start
			{
				position { point 1,0,0 }
				velocity { box 150,-90,-90,360,90,90 }
				size { line 2.0,2.0,4.8,4.8 }
				tint { line 0.56,0.45,0.31,0.28,0.22,0.15 }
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
	spawner "rail_flash"
	{
		count		5,7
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
				size { box 3,5 }
				length { box 14,0,0,22,0,0 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	spawner "heat_mark"
	{
		detail		0.5
		count		1,1

		oriented
		{
			duration	0.3,0.3
			blend	add
			material	"gfx/effects/energy_sparks/launch_flash3"

			start
			{
				position { point 0.2,0,0 }
				tint { line 0.5,1,0.5,0.75,1,0.86 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "linear" }
			}

			end
			{
				size { point 85,85 }
			}
		}
	}
}
