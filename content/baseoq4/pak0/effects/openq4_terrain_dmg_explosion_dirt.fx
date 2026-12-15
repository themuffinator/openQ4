// openQ4: dust and dirt explosion variant for Dark Matter Gun impacts on sand and terrain.
effect effects/openq4_terrain_dmg_explosion_dirt
{
	size	1150

	sound "sound_burst"
	{
		soundShader	"weapon_darkmatter_energy_burst"
	}
	sound "sound_dirt_debris"
	{
		soundShader	"effects_explosion_rock"
	}
	decal "decal"
	{
		decal
		{
			duration	0.002,0.002
			material	"textures/decals/rocketburn"

			start
			{
				size { point 110,110 }
				rotate { line 0,1 }
			}
		}
	}
	spawner "x_boom_oriented"
	{
		count		1,1

		oriented
		{
			duration	0.35,0.35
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
				size { line 500,500,600,600 }
			}
		}
	}
	spawner "x_boom_sprite"
	{
		count		1,1

		sprite
		{
			duration	0.35,0.35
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
				size { line 500,500,600,600 }
				rotate { box -0.5,0.5 relative }
			}
		}
	}
	spawner "x_inner_glow"
	{
		count		3,3

		sprite
		{
			duration	0.25,0.25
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
				rotate { envelope "linear" }
			}

			end
			{
				size { point 500,500 }
				rotate { box -1,1 relative }
			}
		}
	}
	spawner "x_fill"
	{
		start		0.15,0.15
		count		14,14

		sprite
		{
			duration	0.25,0.5
			blend	add
			material	"gfx/effects/weapons/plasma1"
			generatedOriginNormal

			start
			{
				position { sphere 0,-180,-180,0,180,180 surface }
				velocity { box 0,0,0,850,0,0 }
				size { point 90,90 }
				tint { line 0.89,0.76,0.94,0.62,0.24,1 }
				fade { line 0.5,0.9 }
				offset { box 0,-80,-80,0,80,80 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				size { point 440,440 }
				rotate { box -0.17,0.17 relative }
			}
		}
	}
	spawner "dust_shockwave_ring"
	{
		detail		0.5
		start		0.08,0.08
		count		36,36
		locked

		oriented
		{
			duration	1.1,1.5
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 6,-36,-36,6,36,36 surface }
				velocity { box 160,0,0,360,0,0 }
				size { point 48,48 }
				tint { line 0.8,0.69,0.54,0.62,0.52,0.4 }
				fade { point 0 }
				rotate { box 0,0,0,0,0,1 }
			}

			motion
			{
				size { envelope "convexfade" }
				tint { envelope "linear" }
				fade { envelope "pop_fade" }
				rotate { envelope "linear" }
			}

			end
			{
				size { point 185,185 }
				tint { point 0.34,0.28,0.22 }
				fade { point 0.92 }
				rotate { box 0,0,-0.1,0,0,0.1 relative }
			}
		}
	}
	spawner "dirt_eruption"
	{
		start		0.05,0.08
		count		8,10

		sprite
		{
			duration	1.5,2.5
			material	"gfx/effects/particles_shapes/dirt3"
			gravity		0.3,0.42

			start
			{
				position { line 10,-28,-28,185,28,28 linearSpacing }
				velocity { box 240,-95,-95,460,95,95 }
				size { box 95,95,140,140 }
				tint { line 0.74,0.62,0.48,0.48,0.39,0.3 }
				fade { point 0 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "linear" }
				fade { envelope "pop_fade" }
				rotate { envelope "linear" }
			}

			end
			{
				size { box 210,210,300,300 }
				tint { point 0.24,0.19,0.15 }
				fade { point 0.95 }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	spawner "sand_storm_cloud"
	{
		start		0.2,0.3
		count		10,12

		sprite
		{
			duration	2.0,3.2
			material	"gfx/effects/smoke/cloud_alpha3"
			gravity		0.02,0.05

			start
			{
				position { sphere 16,-140,-140,180,140,140 }
				velocity { box 40,-85,-85,140,85,85 }
				size { line 130,130,185,185 }
				tint { line 0.82,0.71,0.56,0.64,0.54,0.42 }
				fade { point 0 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				tint { envelope "linear" }
				fade { envelope "cosine" }
				rotate { envelope "linear" }
			}

			end
			{
				size { line 250,250,350,350 }
				tint { point 0.34,0.28,0.22 }
				fade { point 0.82 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.05,0.08
		count		22,28

		sprite
		{
			duration	1.6,2.6
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.8,0.95

			start
			{
				position { sphere 4,-36,-36,40,36,36 }
				velocity { box 280,-300,-300,680,300,300 }
				size { line 3.0,3.0,11.0,11.0 }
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
				rotate { box -0.7,0.7 relative }
			}

			impact
			{
				bounce	0.22
			}
		}
	}
}
