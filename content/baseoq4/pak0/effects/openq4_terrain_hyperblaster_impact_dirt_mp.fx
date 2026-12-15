// openQ4: lightweight multiplayer dust and dirt impact for hyperblaster bolts on sand and terrain.
effect effects/openq4_terrain_hyperblaster_impact_dirt_mp
{
	size	120

	sound "sound"
	{
		soundShader	"effects_blaster_hit01"
	}
	decal "wall_mark"
	{
		decal
		{
			duration	0.002,0.002
			material	"gfx/effects/decals/blaster_wall_mark3"

			start
			{
				size { point 10,10 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dust_puff"
	{
		count		3,4

		sprite
		{
			duration	0.5,0.8
			material	"gfx/effects/particles_shapes/debris_cloud"
			gravity		0.04,0.06

			start
			{
				position { line 1,0,0,12,0,0 }
				velocity { box 16,-12,-12,50,12,12 }
				acceleration { point -20,0,0 }
				size { line 8,8,12,12 }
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
				size { box 26,26,38,38 }
				fade { point 0.82 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		count		3,5

		sprite
		{
			duration	0.4,0.6
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.9

			start
			{
				position { point 1,0,0 }
				velocity { box 95,-50,-50,200,50,50 }
				size { line 0.5,0.5,2.0,2.0 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}
		}
	}
	spawner "impact_flash"
	{
		count		1,1

		sprite
		{
			duration	0.1,0.1
			blend	add
			material	"gfx/effects/weapons/flash_green"
			generatedNormal

			start
			{
				position { point 2,0,0 }
				size { point 10,10 }
			}

			motion
			{
				fade { envelope "exp_x2" }
			}
		}
	}
}
