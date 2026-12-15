// openQ4: lightweight multiplayer dust and dirt impact for railgun slugs on sand and terrain.
effect effects/openq4_terrain_railgun_impact_dirt_mp
{
	size	220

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
				size { point 7,7 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_geyser"
	{
		count		3,3

		sprite
		{
			duration	0.45,0.7
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.45,0.55

			start
			{
				position { line 2,0,0,24,0,0 linearSpacing }
				velocity { box 130,-28,-28,240,28,28 }
				size { line 16,16,24,24 }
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
				size { line 46,46,66,66 }
				fade { point 0.92 }
			}
		}
	}
	spawner "dust_plume"
	{
		start		0.03,0.03
		count		4,5

		sprite
		{
			duration	0.65,0.95
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.04,0.06

			start
			{
				position { line 2,0,0,28,0,0 }
				velocity { box 20,-18,-18,90,18,18 }
				acceleration { point -28,0,0 }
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
				size { box 44,44,64,64 }
				fade { point 0.82 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.02,0.02
		count		6,8

		sprite
		{
			duration	0.5,0.75
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 140,-85,-85,340,85,85 }
				size { line 1.2,1.2,3.8,3.8 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	spawner "rail_flash"
	{
		count		4,5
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
				size { box 3,4 }
				length { box 12,0,0,18,0,0 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
}
