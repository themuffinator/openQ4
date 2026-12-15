// openQ4: dust and dirt explosion variant for napalm impacts on sand and terrain.
effect effects/openq4_terrain_napalmgun_explosion_dirt
{
	size	420

	sound "sound_explode"
	{
		soundShader	"weapon_napalmgun_explode"
	}
	sound "sound_dirt_debris"
	{
		soundShader	"effects_explosion_rock"
	}
	shake "camerashake"
	{
		duration	0.35,0.35
		scale		2
		attenuateEmitter
		attenuation	200,850
	}
	decal "scorch"
	{
		decal
		{
			duration	0.002,0.002
			material	"textures/decals/rocketburn"

			start
			{
				size { point 100,100 }
				rotate { box 0,1 }
			}
		}
	}
	spawner "dirt_geyser"
	{
		count		6,7

		sprite
		{
			duration	1.3,2.1
			material	"gfx/effects/particles_shapes/dirt2"
			gravity		0.3,0.4

			start
			{
				position { line 6,-18,-18,140,18,18 linearSpacing }
				velocity { box 160,-50,-50,320,50,50 }
				size { box 70,70,105,105 }
				tint { line 0.72,0.6,0.42,0.46,0.37,0.25 }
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
				size { box 155,155,220,220 }
				tint { point 0.22,0.18,0.13 }
				fade { point 0.92 }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	spawner "ground_dust_ring"
	{
		detail		0.5
		count		24,24
		locked

		oriented
		{
			duration	0.9,1.2
			material	"gfx/effects/particles_shapes/debris_cloud"
			generatedNormal

			start
			{
				position { cylinder 4,-26,-26,4,26,26 surface }
				velocity { box 95,0,0,225,0,0 }
				size { point 32,32 }
				tint { line 0.78,0.67,0.5,0.58,0.48,0.34 }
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
				size { point 125,125 }
				fade { point 0.9 }
			}
		}
	}
	spawner "sand_smoke"
	{
		start		0.25,0.35
		count		7,9

		sprite
		{
			duration	1.8,2.8
			material	"gfx/effects/smoke/cloud_alpha3"
			gravity		-0.01,0.03

			start
			{
				position { sphere 12,-75,-75,115,75,75 }
				velocity { box 25,-45,-45,80,45,45 }
				size { line 100,100,145,145 }
				tint { line 0.76,0.65,0.48,0.52,0.43,0.31 }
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
				size { line 195,195,270,270 }
				tint { point 0.25,0.21,0.16 }
				fade { point 0.92 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
	spawner "dirt_clods"
	{
		detail		0.5
		start		0.03,0.05
		count		14,18

		sprite
		{
			duration	1.3,2.1
			material	"gfx/effects/particles_shapes/concrete_chunks"
			gravity		0.85,0.95

			start
			{
				position { sphere 2,-22,-22,24,22,22 }
				velocity { box 200,-200,-200,500,200,200 }
				size { line 2.5,2.5,8.0,8.0 }
				tint { line 0.58,0.47,0.33,0.28,0.22,0.15 }
				rotate { box 0,1 }
			}

			motion
			{
				fade { envelope "linear" }
			}

			impact
			{
				bounce	0.2
			}
		}
	}
	emitter "column_fire"
	{
		duration	0.85,0.85
		count		6,10

		sprite
		{
			duration	0.25,0.55
			material	"gfx/effects/fire/fire1a"

			start
			{
				position { line 0,-12,-12,14,12,12 linearSpacing }
				velocity { box 15,0,0,105,0,0 }
				angle { box 0,0,0,1,1,1 }
				size { line 50,50,75,75 }
				offset { box -2,-2,-2,2,2,2 }
				rotate { box 0,1 }
			}

			motion
			{
				size { envelope "linear" }
				fade { envelope "linear" }
				angle { envelope "linear" }
				rotate { envelope "linear" }
			}

			end
			{
				size { line 65,65,85,85 }
				angle { box -1,-1,-1,1,1,1 relative }
				rotate { box -0.25,0.25 relative }
			}
		}
	}
	emitter "fire_core"
	{
		duration	0.4,0.4
		count		24,28

		sprite
		{
			duration	0.25,0.5
			blend	add
			material	"gfx/effects/fire/fire4a"
			gravity		-0.02,0

			start
			{
				position { line 10,-36,-36,10,36,36 }
				velocity { box 50,-20,-20,125,20,20 }
				size { box 55,55,65,65 }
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
				size { box 40,40,60,60 }
				rotate { box -0.14,0.14 relative }
			}
		}
	}
	emitter "bluefire_core"
	{
		duration	0.35,0.35
		count		20,24

		sprite
		{
			duration	0.25,0.45
			blend	add
			material	"gfx/effects/fire/fire2b"
			gravity		-0.02,0

			start
			{
				position { line 10,-36,-36,10,36,36 }
				velocity { box 25,-20,-20,95,20,20 }
				size { box 45,45,55,55 }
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
				size { box 35,35,45,45 }
				rotate { box -0.2,0.2 relative }
			}
		}
	}
}
