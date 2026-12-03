import bpy, bmesh, math, json, os, traceback
from math import pi, sin, cos, radians
BASE = os.path.expanduser('~/Desktop/Experimental Pedal/Pedal Chassis Design/')
TEX = BASE + 'tex/'
LOG = BASE + 'v3_log.txt'
M = 0.001

def log(s):
    with open(LOG, 'a') as f: f.write(str(s) + '\n')

try:
    open(LOG, 'w').close()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene

    # ---------------- helpers ----------------
    def mk(name, bm, material, loc=(0, 0, 0), rot=(0, 0, 0), bevel=None, smooth=True):
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bmesh.ops.scale(bm, vec=(M, M, M), verts=bm.verts)
        me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free()
        o = bpy.data.objects.new(name, me); bpy.context.collection.objects.link(o)
        o.location = (loc[0] * M, loc[1] * M, loc[2] * M); o.rotation_euler = rot
        if material: me.materials.append(material)
        if smooth:
            for p in me.polygons: p.use_smooth = True
        if bevel:
            b = o.modifiers.new('bev', 'BEVEL'); b.width = bevel[0] * M; b.segments = bevel[1]
            b.limit_method = 'ANGLE'; b.angle_limit = radians(35); b.harden_normals = True
        return o

    def box_bm(w, h, d):
        bm = bmesh.new(); bmesh.ops.create_cube(bm, size=1.0)
        bmesh.ops.scale(bm, vec=(w, h, d), verts=bm.verts); return bm

    def cyl_bm(r, h, seg=64, r2=None):
        bm = bmesh.new()
        bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=seg, radius1=r, radius2=r if r2 is None else r2, depth=h)
        return bm

    def torus_bm(R, r, ns=72, nm=10):
        bm = bmesh.new(); vs = []
        for i in range(ns):
            a = 2 * pi * i / ns; row = []
            for j in range(nm):
                b = 2 * pi * j / nm; rr = R + r * cos(b)
                row.append(bm.verts.new((rr * cos(a), rr * sin(a), r * sin(b))))
            vs.append(row)
        for i in range(ns):
            for j in range(nm):
                bm.faces.new((vs[i][j], vs[(i + 1) % ns][j], vs[(i + 1) % ns][(j + 1) % nm], vs[i][(j + 1) % nm]))
        return bm

    def knurl_bm(ro, ri, h, n):
        bm = bmesh.new(); m = 2 * n; bot = []; top = []
        for i in range(m):
            a = 2 * pi * i / m; r = ro if i % 2 == 0 else ri
            bot.append(bm.verts.new((r * cos(a), r * sin(a), -h / 2)))
            top.append(bm.verts.new((r * cos(a), r * sin(a), h / 2)))
        for i in range(m):
            bm.faces.new((bot[i], bot[(i + 1) % m], top[(i + 1) % m], top[i]))
        bm.faces.new(top); bm.faces.new(bot[::-1]); return bm

    def profile_bm(pts, x0, x1):
        bm = bmesh.new()
        a = [bm.verts.new((x0, y, z)) for y, z in pts]
        b = [bm.verts.new((x1, y, z)) for y, z in pts]
        n = len(pts)
        bm.faces.new(a); bm.faces.new(b[::-1])
        for i in range(n): bm.faces.new((a[i], a[(i + 1) % n], b[(i + 1) % n], b[i]))
        return bm

    def tube_bm(ro, ri, h, seg=64):
        bm = bmesh.new(); ob = []; ot = []; ib = []; it = []
        for i in range(seg):
            a = 2 * pi * i / seg; c, sn = cos(a), sin(a)
            ob.append(bm.verts.new((ro * c, ro * sn, -h / 2))); ot.append(bm.verts.new((ro * c, ro * sn, h / 2)))
            ib.append(bm.verts.new((ri * c, ri * sn, -h / 2))); it.append(bm.verts.new((ri * c, ri * sn, h / 2)))
        for i in range(seg):
            j = (i + 1) % seg
            bm.faces.new((ob[i], ob[j], ot[j], ot[i]))
            bm.faces.new((ib[j], ib[i], it[i], it[j]))
            bm.faces.new((ot[i], ot[j], it[j], it[i]))
            bm.faces.new((ob[j], ob[i], ib[i], ib[j]))
        return bm

    def multi_box_bm(items):
        bm = bmesh.new()
        for (x, y, z, w, h, d) in items:
            t = bmesh.new(); bmesh.ops.create_cube(t, size=1.0)
            bmesh.ops.scale(t, vec=(w, h, d), verts=t.verts)
            bmesh.ops.translate(t, vec=(x, y, z), verts=t.verts)
            me = bpy.data.meshes.new('t'); t.to_mesh(me); t.free(); bm.from_mesh(me); bpy.data.meshes.remove(me)
        return bm

    def plane_bm(w, h):
        bm = bmesh.new(); uv = bm.loops.layers.uv.new('UVMap')
        vs = [bm.verts.new((-w / 2, -h / 2, 0)), bm.verts.new((w / 2, -h / 2, 0)), bm.verts.new((w / 2, h / 2, 0)), bm.verts.new((-w / 2, h / 2, 0))]
        f = bm.faces.new(vs)
        for l, (u, v) in zip(f.loops, [(0, 0), (1, 0), (1, 1), (0, 1)]): l[uv].uv = (u, v)
        return bm

    # ---------------- materials ----------------
    def mat(name, base, metal=0.0, rough=0.5, **kw):
        m = bpy.data.materials.new(name); m.use_nodes = True
        b = m.node_tree.nodes['Principled BSDF']
        b.inputs['Base Color'].default_value = (base[0], base[1], base[2], 1)
        b.inputs['Metallic'].default_value = metal; b.inputs['Roughness'].default_value = rough
        for k, v in kw.items():
            b.inputs[k.replace('_', ' ')].default_value = v
        return m

    def brush(m, lo, hi, bump=0.12, scale=900, axis=(0.02, 1, 1), radial=False):
        nt = m.node_tree; b = nt.nodes['Principled BSDF']
        tc = nt.nodes.new('ShaderNodeTexCoord'); mp = nt.nodes.new('ShaderNodeMapping')
        mp.inputs['Scale'].default_value = axis
        nz = nt.nodes.new('ShaderNodeTexNoise'); nz.inputs['Scale'].default_value = scale; nz.inputs['Detail'].default_value = 5
        rg = nt.nodes.new('ShaderNodeMapRange'); rg.inputs['To Min'].default_value = lo; rg.inputs['To Max'].default_value = hi
        bp = nt.nodes.new('ShaderNodeBump'); bp.inputs['Strength'].default_value = bump; bp.inputs['Distance'].default_value = 0.0004
        nt.links.new(tc.outputs['Object'], mp.inputs['Vector']); nt.links.new(mp.outputs['Vector'], nz.inputs['Vector'])
        nt.links.new(nz.outputs['Fac'], rg.inputs['Value']); nt.links.new(rg.outputs['Result'], b.inputs['Roughness'])
        nt.links.new(nz.outputs['Fac'], bp.inputs['Height']); nt.links.new(bp.outputs['Normal'], b.inputs['Normal'])

    def emit_mat(name, color, strength):
        m = bpy.data.materials.new(name); m.use_nodes = True; nt = m.node_tree
        for n in list(nt.nodes): nt.nodes.remove(n)
        e = nt.nodes.new('ShaderNodeEmission'); e.inputs['Color'].default_value = (color[0], color[1], color[2], 1); e.inputs['Strength'].default_value = strength
        o = nt.nodes.new('ShaderNodeOutputMaterial'); nt.links.new(e.outputs[0], o.inputs['Surface']); return m

    def img_emit(name, path, strength, smudge=True):
        m = bpy.data.materials.new(name); m.use_nodes = True; nt = m.node_tree; b = nt.nodes['Principled BSDF']
        im = bpy.data.images.load(path); im.colorspace_settings.name = 'sRGB'
        t = nt.nodes.new('ShaderNodeTexImage'); t.image = im; t.interpolation = 'Cubic'
        b.inputs['Base Color'].default_value = (0.004, 0.004, 0.005, 1)
        nt.links.new(t.outputs['Color'], b.inputs['Emission Color']); b.inputs['Emission Strength'].default_value = strength
        b.inputs['Coat Weight'].default_value = 1.0; b.inputs['Coat Roughness'].default_value = 0.025
        b.inputs['Roughness'].default_value = 0.06
        if smudge:
            nz = nt.nodes.new('ShaderNodeTexNoise'); nz.inputs['Scale'].default_value = 60; nz.inputs['Detail'].default_value = 6
            rg = nt.nodes.new('ShaderNodeMapRange'); rg.inputs['To Min'].default_value = 0.015; rg.inputs['To Max'].default_value = 0.12
            nt.links.new(nz.outputs['Fac'], rg.inputs['Value']); nt.links.new(rg.outputs['Result'], b.inputs['Coat Roughness'])
        return m

    mBody = mat('anod_black', (0.022, 0.023, 0.026), 0.95, 0.4); brush(mBody, 0.3, 0.5, 0.1, 1200)
    mPlate = mat('anod_graphite', (0.07, 0.074, 0.08), 1.0, 0.32); brush(mPlate, 0.24, 0.42, 0.18, 1400)
    mAlu = mat('alu_silver', (0.78, 0.79, 0.81), 1.0, 0.3); brush(mAlu, 0.22, 0.4, 0.22, 1600)
    mSteel = mat('steel', (0.72, 0.73, 0.75), 1.0, 0.24); brush(mSteel, 0.18, 0.34, 0.16, 1000, (1, 1, 0.03))
    mKnob = mat('knob_anod', (0.03, 0.031, 0.034), 0.9, 0.3); brush(mKnob, 0.22, 0.38, 0.1, 800, (1, 1, 0.05))
    mNickel = mat('nickel', (0.82, 0.83, 0.85), 1.0, 0.2)
    mGold = mat('gold', (0.92, 0.66, 0.22), 1.0, 0.22)
    mPlastic = mat('black_plastic', (0.012, 0.012, 0.014), 0.0, 0.42)
    mBlue = mat('usb3_blue', (0.02, 0.1, 0.5), 0.0, 0.4)
    mRubber = mat('rubber', (0.008, 0.008, 0.009), 0.0, 0.85)
    mGlass = mat('black_glass', (0.003, 0.003, 0.004), 0.0, 0.03, Coat_Weight=1.0, Coat_Roughness=0.02)
    mWhite = mat('white_ink', (0.9, 0.9, 0.92), 0.0, 0.5)
    mCass = mat('cassette', (0.05, 0.052, 0.058), 0.9, 0.42); brush(mCass, 0.28, 0.46, 0.14, 1400)
    mRear = mat('rear_plate', (0.018, 0.019, 0.022), 0.9, 0.45); brush(mRear, 0.32, 0.5, 0.1, 1200)
    mFloor = mat('desk', (0.012, 0.0125, 0.015), 0.0, 0.26, Specular_IOR_Level=0.8)
    nt = mFloor.node_tree; b = nt.nodes['Principled BSDF']
    nz = nt.nodes.new('ShaderNodeTexNoise'); nz.inputs['Scale'].default_value = 900; nz.inputs['Detail'].default_value = 6
    bp = nt.nodes.new('ShaderNodeBump'); bp.inputs['Strength'].default_value = 0.05
    nt.links.new(nz.outputs['Fac'], bp.inputs['Height']); nt.links.new(bp.outputs['Normal'], b.inputs['Normal'])
    PAL = [(1.0, 0.42, 0.10), (0.18, 0.72, 1.0), (0.24, 1.0, 0.43), (1.0, 0.18, 0.33), (0.69, 0.30, 1.0), (1.0, 0.8, 0.1), (0.1, 1.0, 0.88), (0.95, 0.95, 1.0)]
    ledm = [emit_mat('led%d' % i, c, 14.0) for i, c in enumerate(PAL)]
    mLedEnc = emit_mat('led_enc', (0.1, 0.8, 1.0), 9.0)
    mInd = emit_mat('indicator', (1, 1, 1), 5.0)
    mFanDark = mat('fan_dark', (0.01, 0.01, 0.012), 0.2, 0.5)

    # ---------------- chassis (mm) ----------------
    W, D, HF, HR = 485.0, 340.0, 40.0, 112.0
    t8 = math.tan(radians(8)); t15 = math.tan(radians(15))
    y1 = 70.0; z1a = HF + y1 * t8; z1b = z1a + 10; y2 = 140.0; z2 = z1b + (y2 - y1) * t8; y3 = y2 + (HR - z2) / t15
    prof = [(0, 0), (D, 0), (D, HR), (y3, HR), (y2, z2), (y1, z1b), (y1, z1a), (0, HF)]
    CH = 14.0
    mk('Core', profile_bm(prof, -(W / 2 - CH), (W / 2 - CH)), mBody, bevel=(1.6, 4))
    for s in (-1, 1):
        x0, x1 = (s * (W / 2 - CH), s * (W / 2));
        mk('Cheek%d' % s, profile_bm(prof, min(x0, x1), max(x0, x1)), mAlu, bevel=(1.4, 4))
        fins = [(s * (W / 2 + 1.0), 175, z, 2.4, 260, 2.4) for z in (9, 16, 23, 30)]
        mk('Fins%d' % s, multi_box_bm(fins), mAlu, bevel=(0.5, 2))
    for (x, y) in [(-215, 40), (215, 40), (-215, 300), (215, 300)]:
        mk('Foot', cyl_bm(17, 6, 48), mRubber, loc=(x, y, -3), bevel=(1.0, 3))

    DK = {1: (0.0, HF, 8.0), 2: (y1, z1b, 8.0), 3: (y2, z2, 15.0)}
    def dpos(dk, x, a, n):
        y0, z0, deg = dk; t = radians(deg)
        return (x, y0 + a * cos(t) - n * sin(t), z0 + a * sin(t) + n * cos(t))
    def drot(dk): return (radians(dk[2]), 0, 0)
    def put(name, bm, material, dk, x, a, n, bevel=None, smooth=True, extra_rot=0.0):
        r = drot(dk)
        o = mk(name, bm, material, loc=dpos(dk, x, a, n), bevel=bevel, smooth=smooth)
        o.rotation_mode = 'ZYX'; o.rotation_euler = (r[0], 0, extra_rot)
        return o
    L1 = y1 / cos(radians(8)); L3 = (y3 - y2) / cos(radians(15))
    for i, (dk, L) in enumerate([(DK[1], L1), (DK[2], L1), (DK[3], L3)]):
        put('Plate%d' % i, box_bm(W - 40, L - 3, 1.6), mPlate, dk, 0, L / 2, 0.8, bevel=(0.5, 3))
    # rear shelf + vents
    mk('Shelf', box_bm(W - 40, D - y3 - 10, 1.6), mPlate, loc=(0, (y3 + D) / 2 - 1, HR + 0.2), bevel=(0.5, 3))
    vents = [((i - 11.5) * 14, (y3 + D) / 2 - 2, HR + 1.2, 3.0, 22, 0.8) for i in range(24)]
    mk('Vents', multi_box_bm(vents), mPlastic, bevel=(0.3, 2))

    # ---------------- footswitches ----------------
    for ri, dk in enumerate((DK[1], DK[2])):
        for ci in range(5):
            x = (ci - 2) * 85.0; idx = ri * 5 + ci; a = 23.5
            put('FSwell', cyl_bm(23.5, 3.2, 72), mPlastic, dk, x, a, 1.6, bevel=(0.7, 3))
            put('FSled', torus_bm(19.8, 1.15, 72, 8), ledm[idx % 8], dk, x, a, 3.6)
            put('FScap', cyl_bm(16.5, 14, 96), mSteel, dk, x, a, 3.2 + 7, bevel=(3.4, 7))
            put('FSrub', cyl_bm(11.5, 0.7, 64), mRubber, dk, x, a, 3.2 + 14.2, bevel=(0.25, 2))
            tw = img_emit('fs%d' % idx, TEX + 'fs_%d.png' % (idx + 1), 2.6)
            put('FSslab', box_bm(80, 18, 2.4), mGlass, dk, x, 56, 1.2, bevel=(0.6, 3))
            bmp = plane_bm(74, 12)
            put('FSscribble', bmp, tw, dk, x, 56, 2.46, smooth=False)

    # ---------------- encoders ----------------
    for side in (-1, 1):
        for k, a in enumerate((34.0, 86.0, 138.0)):
            x = side * 145.0; idx = (3 if side > 0 else 0) + k
            put('ENCbase', cyl_bm(17.5, 3.4, 72), mPlastic, DK[3], x, a, 1.7, bevel=(0.7, 3))
            put('ENCled', torus_bm(15.9, 0.95, 72, 8), mLedEnc, DK[3], x, a, 3.5)
            kn = put('ENCknob', knurl_bm(12.6, 12.0, 17, 90), mKnob, DK[3], x, a, 3.0 + 8.5, smooth=False, extra_rot=idx * 1.1)
            put('ENCcap', cyl_bm(11.6, 1.6, 64), mPlate, DK[3], x, a, 3.0 + 17 + 0.8, bevel=(0.6, 4))
            ang = idx * 1.1 + 0.6
            put('ENCind', box_bm(1.5, 7.0, 0.35), mInd, DK[3], x + 4.8 * sin(ang), a + 4.8 * cos(ang), 3.0 + 17 + 1.7, extra_rot=-ang)
            tw = img_emit('enc%d' % idx, TEX + 'enc_%d.png' % (idx + 1), 2.6)
            put('ENCslab', box_bm(41, 20.5, 2.4), mGlass, DK[3], x, a - 24, 1.2, bevel=(0.6, 3))
            bmp = plane_bm(35, 14.5)
            put('ENCscribble', bmp, tw, DK[3], x, a - 24, 2.46, smooth=False)

    # ---------------- main screen ----------------
    a = 86.0
    put('ScrFrame', box_bm(236, 155, 4.0), mAlu, DK[3], 0, a, 2.0, bevel=(1.6, 5))
    put('ScrBezel', box_bm(227, 146, 3.0), mGlass, DK[3], 0, a, 4.5, bevel=(1.4, 5))
    ts = img_emit('screen', TEX + 'screen_perform.png', 1.25)
    bmp = plane_bm(217, 135.6)
    put('Screen', bmp, ts, DK[3], 0, a, 6.08, smooth=False)

    # ---------------- rear panel ----------------
    lay = json.load(open(TEX + 'rear_layout.json'))
    PW, PH, PCZ = 473.0, 102.0, 56.0
    mk('RearPlate', box_bm(PW, 3.0, PH), mRear, loc=(0, D + 1.5, PCZ), bevel=(0.8, 3))
    PS = D + 3.0
    for (u0, u1) in lay['cass']:
        mk('Cass', box_bm(u1 - u0, 0.8, 92), mCass, loc=(-(u0 + u1) / 2, PS + 0.4, PCZ), bevel=(0.35, 2))
    PS += 0.8
    # label decal
    lm = bpy.data.materials.new('labels'); lm.use_nodes = True; lnt = lm.node_tree; lb = lnt.nodes['Principled BSDF']
    li = bpy.data.images.load(TEX + 'rear_labels.png'); lt = lnt.nodes.new('ShaderNodeTexImage'); lt.image = li; lt.interpolation = 'Cubic'
    lnt.links.new(lt.outputs['Color'], lb.inputs['Base Color']); lnt.links.new(lt.outputs['Alpha'], lb.inputs['Alpha'])
    lb.inputs['Roughness'].default_value = 0.55
    bml = plane_bm(PW, PH)
    lab = mk('RearLabels', bml, lm, loc=(0, PS + 0.05, PCZ), rot=(pi / 2, 0, pi), smooth=False)

    RY = (-pi / 2, 0, 0)  # cylinder axis -> +Y (rear)
    def rp(name, bm, material, u, z, n, bevel=None, rot=(0, 0, 0)):
        return mk(name, bm, material, loc=(-u, PS + n, z), rot=rot, bevel=bevel)
    def cyl_y(name, r, h, material, u, z, n0, seg=48, bevel=None):
        return rp(name, cyl_bm(r, h, seg), material, u, z, n0 + h / 2, bevel, RY)
    def rect_port(u, z, w, h, mf=mNickel, depth=2.4):
        wl = 0.9
        items = [(0, 0, h / 2 + wl / 2, w + 2 * wl, depth, wl), (0, 0, -h / 2 - wl / 2, w + 2 * wl, depth, wl),
                 (w / 2 + wl / 2, 0, 0, wl, depth, h), (-w / 2 - wl / 2, 0, 0, wl, depth, h)]
        rp('PFrame', multi_box_bm([(x, depth / 2, zz, ww, dd, hh) for (x, _, zz, ww, dd, hh) in items]), mf, u, z, 0, (0.25, 2))
        rp('PHole', box_bm(w, 1.0, h), mPlastic, u, z, 0.4)
    def tube_y(name, ro, ri, h, material, u, z, n0, seg=48, bevel=None):
        return rp(name, tube_bm(ro, ri, h, seg), material, u, z, n0 + h / 2, bevel, RY)
    def xlr(u, z, combo=False):
        tube_y('XRing', 12.6, 10.9, 3.6, mNickel, u, z, 0, 72, (0.3, 2))
        cyl_y('XIn', 11.0, 1.0, mPlastic, u, z, 0, 64)
        if combo:
            tube_y('JRing', 5.3, 4.2, 2.8, mNickel, u, z + 1.0, 0.9, 40, (0.2, 2)); cyl_y('JHole', 4.3, 0.6, mPlastic, u, z + 1.0, 0.9, 32)
            pins = [(0, -6.4), (-5.4, 3.4), (5.4, 3.4)]
        else:
            pins = [(0, -4.4), (-4.4, 2.6), (4.4, 2.6)]
        for dx, dz in pins: cyl_y('Pin', 1.2, 2.2, mNickel, u + dx, z + dz, 0.4, 16)
    def trs(u, z):
        cyl_y('TNut', 8.8, 1.6, mNickel, u, z, 0, 6)
        tube_y('TBush', 6.4, 4.5, 4.0, mNickel, u, z, 0, 40, (0.3, 2)); cyl_y('THole', 4.6, 1.2, mPlastic, u, z, 0, 32)
        cyl_y('TTip', 1.4, 3.0, mNickel, u, z, 0.2, 16)
    def din(u, z):
        tube_y('DRing', 9.9, 8.3, 3.4, mNickel, u, z, 0, 64, (0.3, 2)); cyl_y('DIn', 8.4, 1.0, mPlastic, u, z, 0, 56)
        for j in range(5):
            ang = pi + j * pi / 4; cyl_y('DPin', 0.9, 2.0, mNickel, u + 5.6 * cos(ang), z - 5.6 * sin(ang) + 0.0, 0.4, 12)
    def toggle(u, z):
        rp('TgBase', box_bm(11, 1.2, 5), mPlastic, u, z, 0.6, (0.3, 2))
        rp('TgLever', cyl_bm(1.3, 6, 16), mNickel, u - 2.2, z, 3.2, (0.2, 2), (0, radians(80), 0))
    for kind, u, z in lay['conns']:
        if kind == 'combo': xlr(u, z, True)
        elif kind == 'xlr': xlr(u, z)
        elif kind == 'trs': trs(u, z)
        elif kind == 'din': din(u, z)
        elif kind == 'tog': toggle(u, z)
        elif kind == 'usbc':
            rect_port(u, z, 9.0, 3.2); rp('Tongue', box_bm(6.4, 0.5, 1.0), mNickel, u, z, 0.7)
        elif kind == 'usba':
            rect_port(u, z, 13.2, 5.6); rp('Tongue', box_bm(10.5, 1.0, 1.6), mBlue, u, z - 0.6, 0.9)
        elif kind == 'rj45':
            rect_port(u, z, 15.4, 13.2); rp('RJgold', box_bm(9.5, 0.5, 0.6), mGold, u, z + 3.4, 0.7)
            rp('RJbody', box_bm(10.5, 1.6, 6), mPlastic, u, z - 1.0, 1.0)
        elif kind == 'sd': rect_port(u, z, 25.0, 2.6);
        elif kind == 'kens': rect_port(u, z, 6.6, 2.6)
        elif kind == 'rca':
            tube_y('RCARing', 5.6, 4.1, 3.2, mNickel, u, z, 0, 40, (0.2, 2)); cyl_y('RCAIn', 4.2, 1.0, mPlastic, u, z, 0, 32); cyl_y('RCAPin', 1.0, 2.8, mGold, u, z, 0, 16)
        elif kind == 'bnc':
            tube_y('BNCRing', 5.6, 3.9, 3.4, mNickel, u, z, 0, 40, (0.2, 2)); cyl_y('BNCIn', 4.0, 1.0, mPlastic, u, z, 0, 32); cyl_y('BNCPin', 0.8, 2.8, mGold, u, z, 0, 16)
            for dz in (-4.8, 4.8): cyl_y('BNCstud', 0.9, 2.6, mNickel, u, z + dz, 0.3, 12)
        elif kind == 'fan':
            tube_y('FanRing', 21.8, 20.2, 4.0, mNickel, u, z, 0, 96, (0.3, 2)); cyl_y('FanDark', 20.3, 0.8, mFanDark, u, z, 0, 96)
            for j in range(7):
                ang = 2 * pi * j / 7
                rp('FanBlade', box_bm(5.0, 0.5, 14.0), mFanDark, u + 11 * sin(ang), z + 11 * cos(ang), 1.4, None, (0, ang, radians(20)))
            rp('FanHub', cyl_bm(5.5, 2.2, 32), mPlate, u, z, 1.2, (0.4, 2), RY)
            for R in (6.2, 11.4, 16.6):
                rp('GrillRing', torus_bm(R, 0.45, 64, 6), mNickel, u, z, 3.4, None, (pi / 2, 0, 0))
            for j in range(8):
                ang = pi * j / 8
                rp('GrillSpoke', box_bm(41, 0.8, 0.8), mNickel, u, z, 3.4, None, (0, ang, 0))
        elif kind == 'iec':
            rect_port(u, z, 50.0, 28.0, mNickel, 4.0)
            for dx in (-8, 8): rp('IECblade', box_bm(1.6, 4.0, 6.5), mNickel, u + dx, z + 4.5, 1.8)
            rp('IECearth', box_bm(6.5, 4.0, 1.6), mNickel, u, z - 5.5, 1.8)
            for dx in (-31.5, 31.5): rp('IECscrew', box_bm(3.4, 1.2, 9.5), mNickel, u + dx, z, 0.6, (0.4, 2))
        elif kind == 'fuse':
            rect_port(u, z, 29.0, 6.0); rp('FuseSlot', box_bm(10, 1.4, 1.2), mNickel, u, z, 1.0)
        elif kind == 'rocker':
            rp('RockBase', box_bm(15, 2.0, 9), mPlastic, u, z, 1.0, (0.5, 3))
            rp('RockSw', box_bm(12.6, 3.0, 7), mPlastic, u, z, 3.2, (0.9, 4), (radians(8), 0, 0))
            rp('RockMark', box_bm(1.0, 0.3, 4.2), mWhite, u, z, 4.9, None, (radians(8), 0, 0))

    # ---------------- studio ----------------
    fl = mk('Desk', box_bm(5000, 5000, 4), mFloor, loc=(0, 170, -8))
    world = bpy.data.worlds.new('W'); sc.world = world; world.use_nodes = True; wn = world.node_tree
    for n in list(wn.nodes): wn.nodes.remove(n)
    out = wn.nodes.new('ShaderNodeOutputWorld'); mix = wn.nodes.new('ShaderNodeMixShader'); lp = wn.nodes.new('ShaderNodeLightPath')
    bg1 = wn.nodes.new('ShaderNodeBackground'); bg2 = wn.nodes.new('ShaderNodeBackground')
    bg1.inputs['Color'].default_value = (0.012, 0.013, 0.016, 1); bg1.inputs['Strength'].default_value = 1.0
    hdri = os.path.join(bpy.utils.system_resource('DATAFILES'), 'studiolights', 'world', 'studio.exr')
    if os.path.exists(hdri):
        et = wn.nodes.new('ShaderNodeTexEnvironment'); et.image = bpy.data.images.load(hdri); wn.links.new(et.outputs['Color'], bg2.inputs['Color'])
        bg2.inputs['Strength'].default_value = 0.10
    else:
        bg2.inputs['Color'].default_value = (0.25, 0.27, 0.3, 1); bg2.inputs['Strength'].default_value = 0.4
    wn.links.new(lp.outputs['Is Camera Ray'], mix.inputs['Fac'])
    wn.links.new(bg2.outputs[0], mix.inputs[1]); wn.links.new(bg1.outputs[0], mix.inputs[2]); wn.links.new(mix.outputs[0], out.inputs['Surface'])

    def area(name, loc, size, energy, target=(0, 170, 60), col=(1, 1, 1), shape='RECTANGLE', sy=None):
        ld = bpy.data.lights.new(name, 'AREA'); ld.energy = energy; ld.shape = shape; ld.size = size[0] * M
        if shape == 'RECTANGLE': ld.size_y = (sy if sy else size[1]) * M
        ld.color = col; o = bpy.data.objects.new(name, ld); bpy.context.collection.objects.link(o)
        o.location = tuple(v * M for v in loc)
        tg = bpy.data.objects.new(name + '_t', None); bpy.context.collection.objects.link(tg); tg.location = tuple(v * M for v in target)
        c = o.constraints.new('TRACK_TO'); c.target = tg; c.track_axis = 'TRACK_NEGATIVE_Z'; c.up_axis = 'UP_Y'; return o
    area('Key', (-650, -520, 780), (1000, 700), 150, col=(1.0, 0.96, 0.9))
    area('Rim', (700, 800, 450), (1400, 160), 110, col=(0.75, 0.85, 1.0))
    area('Fill', (750, -300, 300), (700, 500), 30, col=(0.9, 0.94, 1.0))
    area('Top', (0, 170, 1100), (900, 300), 40)
    area('RearSoft', (-150, 1150, 380), (800, 300), 50, target=(0, 340, 60), col=(1, 0.97, 0.94))

    # ---------------- cameras ----------------
    shots = {
        'hero_front': ((-420, -640, 430), (0, 165, 55), 55, 11.0),
        'hero_rear': ((-470, 920, 340), (0, 200, 60), 55, 11.0),
        'top': ((0, 120, 1250), (0, 170, 0), 70, 11.0),
        'rear_close': ((-110, 660, 160), (-100, 340, 66), 85, 4.5),
        'screen_close': ((-300, -80, 310), (-40, 222, 100), 75, 3.5),
    }
    for nm, (loc, tg, lens, fs) in shots.items():
        cd = bpy.data.cameras.new(nm); cd.lens = lens; cd.sensor_width = 36
        co = bpy.data.objects.new(nm, cd); bpy.context.collection.objects.link(co); co.location = tuple(v * M for v in loc)
        te = bpy.data.objects.new(nm + '_focus', None); bpy.context.collection.objects.link(te); te.location = tuple(v * M for v in tg)
        c = co.constraints.new('TRACK_TO'); c.target = te; c.track_axis = 'TRACK_NEGATIVE_Z'; c.up_axis = 'UP_Y'
        cd.dof.use_dof = True; cd.dof.focus_object = te; cd.dof.aperture_fstop = fs
        cd.clip_start = 0.02; cd.clip_end = 20.0
    sc.camera = bpy.data.objects['hero_front']

    # ---------------- render settings ----------------
    sc.render.engine = 'CYCLES'; cy = sc.cycles; cy.device = 'CPU'
    cy.samples = 24; cy.use_adaptive_sampling = True; cy.adaptive_threshold = 0.03
    cy.use_denoising = True; cy.denoiser = 'OPENIMAGEDENOISE'
    cy.max_bounces = 7; cy.diffuse_bounces = 3; cy.glossy_bounces = 5; cy.transmission_bounces = 3
    cy.sample_clamp_indirect = 6.0; cy.caustics_reflective = False; cy.caustics_refractive = False
    sc.render.resolution_x = 960; sc.render.resolution_y = 540; sc.render.resolution_percentage = 100
    sc.view_settings.view_transform = 'AgX'; 
    try: sc.view_settings.look = 'AgX - Medium High Contrast'
    except Exception: pass
    sc.view_settings.exposure = -0.4
    sc.render.image_settings.file_format = 'PNG'; sc.render.image_settings.color_mode = 'RGB'
    bpy.ops.wm.save_as_mainfile(filepath=BASE + 'pedal_3d_v3.blend')
    log('BUILD SAVED')
    final = os.path.exists(BASE + 'FINAL')
    if final:
        sc.render.resolution_x = 1920; sc.render.resolution_y = 1080; cy.samples = 64; cy.adaptive_threshold = 0.015
    else:
        sc.render.resolution_x = 720; sc.render.resolution_y = 405; cy.samples = 14
    only = open(BASE + 'ONLY.txt').read().split() if os.path.exists(BASE + 'ONLY.txt') else list(shots)
    for nm in [n for n in shots if n in only]:
        sc.camera = bpy.data.objects[nm]
        sc.render.filepath = BASE + ('pedal_v3_%s.png' if final else 'prev_%s.png') % nm
        bpy.ops.render.render(write_still=True)
        log('DONE ' + nm)
    log('ALL DONE')
except Exception:
    log(traceback.format_exc())
