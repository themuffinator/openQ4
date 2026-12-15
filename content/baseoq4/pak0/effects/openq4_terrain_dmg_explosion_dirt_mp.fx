// openQ4: multiplayer-tuned dust and dirt explosion for Dark Matter Gun impacts on sand and terrain.
effect effects/openq4_terrain_dmg_explosion_dirt_mp
{
	size	860

	sound "sound_burst"
	{
		soundShader	"weapon_darkmatter_energy_burst"
	}
	decal "decal"
	{
		decal
		{
			duration	0.002,0.002
			material	"textures/decals/rocketburn"

			start
			{
				size { point 96,96 }
				rotate { line 0,1 }
			}
		}
	}
	spawner "x_boom_oriented"
	{
		count		1,1

		oriented
		{
			duration	0.32,0.32
			material	"gfx/effects/weapons/darkmatter"

			start
			{
				position { point 1,0,0 }
				size { point 2,2 }
			}

			motion
			{
				size { envelope "cosine" }
				fade { envelope "linear" }
			}

			end
			{
				size { line 440,440,520,520 }
			}
		}
	}
	spawner "x_boom_sprite"
	{
		count		1,1

		sprite
		{
			duration	0.32,0.32
			material	"gfx/effects/weapons/darkmatter"

			start
			{
				size { point 2,2 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "cosine" }
				fade { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				size { line 440,440,520,520 }
				rotate { box -0.5,0.5 relative }
			}
		}
	}
	spawner "x_inner_glow"
	{
		count		2,2

		sprite
		{
			duration	0.24,0.24
			blend	add
			material	"gfx/effects/energy_sparks/spark_blue"

			start
			{
				size { point 2,2 }
				tint { point 1,0.75,1 }
				rotate { box -0.5,0.5 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "linear" }
			}

			end
			{
				size { point 440,440 }
			}
		}
	}
	spawner "dust_shockwave_ring"
	{
		detail		0.5
		start		0.06,0.06
		count		22,22
		locked

		oriented
		{
			duration	0.75,1.0
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 6,-30,-30,6,30,30 surface }
				velocity { box 140,0,0,300,0,0 }
				size { point 40,40 }
				tint { line 0.8,0.69,0.54,0.62,0.52,0.4 }
				fade { point 0 }
				rotate { box 0,0,0,0,0,1 }
			}

			motion
			{
				size { envelope "convexfade" }
				fade { envelope "pop_fade" }
			}

			end
			{
				size { point 145,145 }
				fade { point 0.84 }
			}
		}
	}
	spawner "dirt_eruption"
	{
		start		0.05,0.06
		count		5,6

		sprite
		{
			duration	0.9,1.35
			material	"gfx/effects/particles_shapes/dirt3"
			gravity		0.38,0.48

			start
			{
				position { line 8,-22,-22,140,22,22 linearSpacing }
				velocity { box 200,-75,-75,380,75,75 }
				size { box 80,80,115,115 }
				tint { line 0.74,0.62,0.48,0.48,0.39,0.3 }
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
				size { box 165,165,230,230 }
				fade { point 0.88 }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.04,0.06
		count		14,18

		sprite
		{
			duration	0.95,1.45
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.95

			start
			{
				position { sphere 4,-28,-28,32,28,28 }
				velocity { box 240,-240,-240,560,240,240 }
				size { line 2.6,2.6,8.5,8.5 }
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
