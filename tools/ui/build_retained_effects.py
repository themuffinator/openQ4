#!/usr/bin/env python3
"""Author game-driven scene focus, recovery and death, without script edits."""
import argparse
import build_retained_screens as ui

def product(*args): return {'op':'*','args':list(args)}
def total(*args):
    acc = args[0]
    for item in args[1:]:
        acc = {'op': '+', 'args': [acc, item]}
    return acc
def state(name): return {'state':name}
def fdp(fraction, dp=0.0):
    if dp == 0.0:
        return {'fraction': fraction}
    return {'fraction': fraction, 'dp': round(dp, 3)}

def marine_visor_paths():
    """Restrained 45-degree chamfered Marine optical frame brackets and side
    calibration rails, clear of MP corner/center HUD regions at every aspect."""
    core = ui.stroke(ui.solid(ui.rgb('#D9382C', 0.78)), 1.5, minimum=1, join='miter', cap='butt')
    glow = ui.stroke(ui.solid(ui.rgb('#7A140E', 0.34)), 4.5, minimum=1, join='round', cap='round')
    tick = ui.stroke(ui.solid(ui.rgb('#C83228', 0.56)), 1.25, minimum=1, join='miter', cap='butt')
    paths = []
    # Four 45-degree chamfered corner brackets around the optical frame (15%-85% x, 24%-72% y).
    arm_x, arm_y, cut = 26.0, 20.0, 6.0
    corners = (
        ('tl', 0.15, 0.24,  1,  1),
        ('tr', 0.85, 0.24, -1,  1),
        ('bl', 0.15, 0.72,  1, -1),
        ('br', 0.85, 0.72, -1, -1),
    )
    for tag, fx, fy, sx, sy in corners:
        pts = [
            (fdp(fx, sx * arm_x), fdp(fy)),
            (fdp(fx, sx * cut),   fdp(fy)),
            (fdp(fx),             fdp(fy, sy * cut)),
            (fdp(fx),             fdp(fy, sy * arm_y)),
        ]
        paths.append(ui.path(f'corner-{tag}-glow', pts, stroke=glow, closed=False, blend='additive'))
        paths.append(ui.path(f'corner-{tag}',      pts, stroke=core, closed=False, blend='additive'))
        # Tiny inner chamfer notch reinforcing the 45-degree military motif.
        notch = [
            (fdp(fx, sx * (cut + 5.0)), fdp(fy, sy * 4.0)),
            (fdp(fx, sx * 4.0),         fdp(fy, sy * (cut + 5.0))),
        ]
        paths.append(ui.path(f'notch-{tag}', notch, stroke=tick, closed=False, blend='additive'))
    # Mid-horizon side optical calibration rails (9% / 91% x, centered vertically).
    for tag, fx, sx in (('l', 0.09, 1), ('r', 0.91, -1)):
        rail = [
            (fdp(fx, sx * 5.0), fdp(0.5, -36.0)),
            (fdp(fx),           fdp(0.5, -31.0)),
            (fdp(fx),           fdp(0.5,  31.0)),
            (fdp(fx, sx * 5.0), fdp(0.5,  36.0)),
        ]
        paths.append(ui.path(f'rail-{tag}-glow', rail, stroke=glow, closed=False, blend='additive'))
        paths.append(ui.path(f'rail-{tag}',      rail, stroke=tick, closed=False, blend='additive'))
        for idx, dy in enumerate((-18.0, 0.0, 18.0)):
            reach = 9.0 if dy == 0.0 else 5.5
            paths.append(ui.path(f'tick-{tag}-{idx}', [
                (fdp(fx),             fdp(0.5, dy)),
                (fdp(fx, sx * reach), fdp(0.5, dy)),
            ], stroke=tick, closed=False, blend='additive'))
    return paths

def strogg_visor_paths():
    """Angular 30-degree Strogg cybernetic ocular brackets and side fangs in
    burnt amber-crimson, clear of MP corner/center HUD regions."""
    core = ui.stroke(ui.solid(ui.rgb('#F06418', 0.80)), 1.5, minimum=1, join='miter', cap='butt')
    glow = ui.stroke(ui.solid(ui.rgb('#8A2606', 0.36)), 4.5, minimum=1, join='round', cap='round')
    tick = ui.stroke(ui.solid(ui.rgb('#DC4E10', 0.58)), 1.25, minimum=1, join='miter', cap='butt')
    paths = []
    # Four angular 30-degree stepped Strogg ocular chevrons.
    corners = (
        ('tl', 0.15, 0.24,  1,  1),
        ('tr', 0.85, 0.24, -1,  1),
        ('bl', 0.15, 0.72,  1, -1),
        ('br', 0.85, 0.72, -1, -1),
    )
    for tag, fx, fy, sx, sy in corners:
        pts = [
            (fdp(fx, sx * 28.0), fdp(fy)),
            (fdp(fx, sx * 10.0), fdp(fy)),
            (fdp(fx),            fdp(fy, sy * 6.0)),
            (fdp(fx),            fdp(fy, sy * 22.0)),
        ]
        paths.append(ui.path(f'scorner-{tag}-glow', pts, stroke=glow, closed=False, blend='additive'))
        paths.append(ui.path(f'scorner-{tag}',      pts, stroke=core, closed=False, blend='additive'))
        fang = [
            (fdp(fx, sx * 16.0), fdp(fy, sy * 5.0)),
            (fdp(fx, sx * 6.0),  fdp(fy, sy * 5.0)),
            (fdp(fx, sx * 2.0),  fdp(fy, sy * 13.0)),
        ]
        paths.append(ui.path(f'sfang-{tag}', fang, stroke=tick, closed=False, blend='additive'))
    # Mid-horizon Strogg side ocular brackets.
    for tag, fx, sx in (('l', 0.09, 1), ('r', 0.91, -1)):
        rail = [
            (fdp(fx, sx * 7.0), fdp(0.5, -38.0)),
            (fdp(fx),           fdp(0.5, -24.0)),
            (fdp(fx, sx * 3.0), fdp(0.5,   0.0)),
            (fdp(fx),           fdp(0.5,  24.0)),
            (fdp(fx, sx * 7.0), fdp(0.5,  38.0)),
        ]
        paths.append(ui.path(f'srail-{tag}-glow', rail, stroke=glow, closed=False, blend='additive'))
        paths.append(ui.path(f'srail-{tag}',      rail, stroke=tick, closed=False, blend='additive'))
        for idx, dy in enumerate((-14.0, 14.0)):
            paths.append(ui.path(f'stick-{tag}-{idx}', [
                (fdp(fx, sx * 2.0),  fdp(0.5, dy)),
                (fdp(fx, sx * 10.0), fdp(0.5, dy)),
            ], stroke=tick, closed=False, blend='additive'))
    return paths

def document():
    doc=ui.Document('openq4.view-effects')
    for name in ('recovery_amount','death_amount','death_shock','death_focus','death_tunnel',
                 'death_fault','death_pulse','death_strogg','death_phase','death_visor','death_fallback',
                 'crash_focus','crash_lids','wheel_amount','wheel_blur'):
        doc.state[name]={'type':'number','initial':0}
    def filter(ident,source,blur,saturation,boost=None,blur_source=None):
        node=ui.group(ident,{**ui.FULL,'display':ui.keyword('none'),
                      'backdrop-blur':ui.length(0),'backdrop-saturate':ui.number(1)})
        doc.bind(ident+'.display',ident,'display',{'op':'select','args':[{'op':'>','args':[state(source),.001]},'block','none']})
        sigma=product(state(blur_source or source),blur)
        if boost:
            sigma={'op':'+','args':[sigma,product(state(boost),4.5)]}
        doc.bind(ident+'.blur',ident,'backdrop-blur',sigma)
        doc.bind(ident+'.saturation',ident,'backdrop-saturate',{'op':'-','args':[1,product(state(source),saturation)]})
        return node
    def veil(ident,color,source,stops=None,vertical=False,multiplier=None):
        # Independent view-space edges form a smooth vignette at any aspect;
        # corners naturally darken more without squeezing camera geometry.
        paths=[]
        edges=[((0,0),(0,{'fraction':1}))] if vertical else [((0,0),({'fraction':1},0)),((0,0),(0,{'fraction':1}))]
        stops=stops or [(0,.66),(.1,.34),(.28,.05),(.5,0),(.72,.05),(.9,.34),(1,.66)]
        for n,(start,end) in enumerate(edges):
            paths.append(ui.path('wash-'+str(n),[(0,0),({'fraction':1},0),({'fraction':1},{'fraction':1}),(0,{'fraction':1})],
              fill=ui.linear(start,end,[(at,ui.rgb(color,alpha)) for at,alpha in stops])))
        node=ui.vector(ident,{**ui.FULL,'opacity':ui.number(0)},paths)
        value=product(state(source),state(multiplier)) if multiplier else state(source)
        doc.bind(ident+'.opacity',ident,'opacity',value)
        return node
    # Single-pass optical death post-process: peripheral defocus, impact streak,
    # chromatic split, visor fault, filmic cold split-tone with selective
    # crimson/ember retention, elliptical tunnel iris, dying heartbeat pulse and
    # fine grain/scanlines. Runs directly on the window capture when soft focus
    # is available; fallback vector veils cover GLES / opaque-backing / VR.
    death_optics=ui.group('death-optics',{**ui.FULL,'display':ui.keyword('none'),
        'backdrop-death-grade':ui.number(0),'backdrop-death-trauma':ui.number(0),
        'backdrop-death-tunnel':ui.number(0),'backdrop-death-fault':ui.number(0),
        'backdrop-death-pulse':ui.number(0),'backdrop-death-strogg':ui.number(0),
        'backdrop-death-phase':ui.number(0)})
    death_active={'op':'>','args':[total(
        state('death_amount'),state('death_shock'),state('death_focus'),
        state('death_tunnel'),state('death_fault'),state('death_pulse')),.001]}
    doc.bind('death-optics.display','death-optics','display',{'op':'select','args':[
        {'op':'>','args':[state('death_fallback'),.5]},'none',
        {'op':'select','args':[death_active,'block','none']}]})
    doc.bind('death-optics.grade','death-optics','backdrop-death-grade',state('death_amount'))
    doc.bind('death-optics.trauma','death-optics','backdrop-death-trauma',{'op':'clamp','args':[
        {'op':'+','args':[product(state('death_shock'),.72),product(state('death_focus'),.48)]},0,1]})
    doc.bind('death-optics.tunnel','death-optics','backdrop-death-tunnel',state('death_tunnel'))
    doc.bind('death-optics.fault','death-optics','backdrop-death-fault',state('death_fault'))
    doc.bind('death-optics.pulse','death-optics','backdrop-death-pulse',state('death_pulse'))
    doc.bind('death-optics.strogg','death-optics','backdrop-death-strogg',state('death_strogg'))
    doc.bind('death-optics.phase','death-optics','backdrop-death-phase',state('death_phase'))

    visor_marine=ui.vector('death-visor-marine',{**ui.FULL,'opacity':ui.number(0)},marine_visor_paths())
    doc.bind('death-visor-marine.opacity','death-visor-marine','opacity',{'op':'select','args':[
        {'op':'<','args':[state('death_strogg'),.5]},state('death_visor'),0]})
    visor_strogg=ui.vector('death-visor-strogg',{**ui.FULL,'opacity':ui.number(0)},strogg_visor_paths())
    doc.bind('death-visor-strogg.opacity','death-visor-strogg','opacity',{'op':'select','args':[
        {'op':'>=','args':[state('death_strogg'),.5]},state('death_visor'),0]})

    # Isotropic dp sigma, two-pass Gaussian filtering on the live scene. The
    # wheel pass is submitted before the HUD; wheel artwork stays unfiltered.
    # The wheel's blur follows wheel_blur: zero while the renderer's depth of
    # field focuses the view weapon, the wheel's blend when it cannot.
    nodes=[filter('wheel-focus','wheel_amount',8,.06,blur_source='wheel_blur'),
           filter('recovery-focus','recovery_amount',20,.30),
           veil('recovery-periphery','#33271E','recovery_amount'),
           # Warm, heavy eyes distinguish the crash from the colder death
           # grade. Soft vertical shading keeps a wide, unobstructed center.
           filter('crash-focus','crash_focus',16,.38),
           veil('crash-periphery','#241B15','crash_focus'),
           veil('crash-eyelids','#050403','crash_lids',
                [(0,.84),(.10,.68),(.22,.30),(.36,.04),(.46,0),(.56,0),(.70,.04),(.84,.26),(1,.72)],vertical=True),
           death_optics,
           # Fallback linear veils for hosts without backdrop shader support.
           veil('death-vignette','#080A0F','death_amount',multiplier='death_fallback'),
           veil('death-tunnel','#06070B','death_tunnel',
                [(0,.34),(.1,.28),(.25,.15),(.4,.02),(.5,0),(.6,.02),(.75,.15),(.9,.28),(1,.34)],multiplier='death_fallback'),
           veil('death-afterimage','#8A1E18','death_shock',multiplier='death_fallback'),
           visor_marine,
           visor_strogg]
    result=doc.build(ui.group('screen',{**ui.FULL,'pointer-events':ui.keyword('none')},nodes))
    result['canvas']['minWidth']=960
    return result

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--check',action='store_true');args=parser.parse_args()
    target=ui.PAK0/'guis/hud/view_effects.rui';text=ui.render(document()).replace('build_retained_screens.py','build_retained_effects.py')
    if args.check:
        if not target.exists() or target.read_text(encoding='utf-8')!=text.replace('\r\n','\n'):raise SystemExit('stale view effects document')
    else:
        target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes(text.encode('utf-8'));print(target.relative_to(ui.ROOT))

if __name__=='__main__':main()
