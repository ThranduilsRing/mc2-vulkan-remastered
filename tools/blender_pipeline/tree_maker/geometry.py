"""Seeded branching skeletons and UV-mapped surface meshes, in Blender metres."""
import math
import random

import bpy
from mathutils import Vector

TAU = math.tau
UP = Vector((0, 0, 1))


def radial(angle):
    return Vector((math.cos(angle), math.sin(angle), 0))


class Surface:
    def __init__(self):
        self.points = []
        self.faces = []
        self.uv = []

    def grid(self, rows, uv_rows):
        offset = len(self.points)
        width = len(rows[0])
        self.points.extend(p for row in rows for p in row)
        self.uv.extend(p for row in uv_rows for p in row)
        for row in range(len(rows)-1):
            for col in range(width-1):
                i = offset + row*width + col
                self.faces.append((i, i+1, i+width+1, i+width))

    def object(self, name, mat, smooth):
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(self.points, [], self.faces)
        uv = mesh.uv_layers.new(name="UVMap")
        for loop in mesh.loops:
            uv.data[loop.index].uv = self.uv[loop.vertex_index]
        if smooth:
            mesh.polygons.foreach_set("use_smooth", [True]*len(mesh.polygons))
        mesh.materials.append(mat)
        ob = bpy.data.objects.new(name, mesh)
        bpy.context.collection.objects.link(ob)
        return ob


def tube(surface, path, radii, sides):
    if sides < 3:
        return
    rows, uv = [], []
    distance = 0.
    axis = (path[-1]-path[0]).normalized()
    reference = Vector((1, 0, 0)) if abs(axis.x) < .8 else Vector((0, 1, 0))
    for i, (p, r) in enumerate(zip(path, radii)):
        d = (path[min(i+1, len(path)-1)]-path[max(0, i-1)]).normalized()
        x = d.cross(reference).normalized()
        y = d.cross(x)
        if i:
            distance += (p-path[i-1]).length
        rows.append([p+r*(x*math.cos(TAU*j/sides)+y*math.sin(TAU*j/sides)) for j in range(sides+1)])
        uv.append([(j/sides, distance/max(.12, TAU*radii[0])) for j in range(sides+1)])
    surface.grid(rows, uv)


def strip(surface, start, along, width, side, bend, tile, segments):
    rows, uv = [], []
    for j in range(segments+1):
        t = j/segments
        mid = start + along*t + bend*(4*t*(1-t))
        rows.append([mid-side*width, mid+side*width])
        uv.append([((tile % 2+u)/2, (tile//2+t)/2) for u in (0., 1.)])
    surface.grid(rows, uv)


def make(config, lod, mats):
    rng = random.Random(config["seed"])
    trunk, branches = config["trunk"], config["branches"]
    form = config["form"]
    h, radius = trunk["height"], trunk["radius"]
    spread, count = branches["spread"], branches["count"]
    angle = rng.uniform(0, TAU)
    drift = radial(angle)*trunk["lean"]*h

    def spine(t):
        return UP*h*t + drift*t*t + radial(angle+1.4)*(.023*h*math.sin(t*math.pi))

    wood, foliage = Surface(), Surface()
    trunk_steps = [16, 10, 6][lod]
    top = .95 if form == "pine" else (.86 if form == "palm" else .78)
    ts = [top*i/trunk_steps for i in range(trunk_steps+1)]
    taper = .3 if form == "palm" else .94
    tube(wood, [spine(t) for t in ts],
         [radius*(1-taper*t/top+.40*math.exp(-20*t)) for t in ts], [18, 12, 8][lod])
    target = config["target_triangles"][lod]
    anchors = []
    for i in range(count):
        t = (i+.5)/count
        a = i*2.39996 + angle + rng.uniform(-.23, .23)
        axis, transverse = radial(a), radial(a+math.pi/2)
        jitter = rng.uniform(.87, 1.11)
        if form == "broadleaf":
            z = .29+.48*t
            length = spread*(1-.56*t**2)*jitter
            base = spine(z)
            fork = base+axis*(length*.48)+UP*h*(.095+.025*t)
            tip = base+axis*length+UP*h*(.23-.10*t)
            tube(wood, [base, fork, tip], [radius*(.49-.22*t), radius*.26, radius*.058], [8, 5, 3][lod])
            for side in (-1, 1):
                tip2 = fork + axis*length*.37+side*transverse*length*.42+UP*h*.109
                tube(wood, [fork, tip2], [radius*.22, radius*.037], [5, 4, 0][lod])
                anchors.append((tip2, axis, .78))
            anchors.append((tip, axis, 1.))
        elif form == "pine":
            crown_base = {"fir": .06, "open_pine": .48}.get(config["species"], .18)
            z = crown_base+(.94-crown_base)*t
            base = spine(z)
            taper = (1.-.93*t) if config["species"] != "open_pine" else (.30+.70*math.sin(math.pi*t))*(1.-.75*t)
            length = spread*taper*jitter
            middle = base+axis*(length*.58)-UP*h*(.027*(1-t))
            tip = base+axis*length+UP*h*.012
            tube(wood, [base, middle, tip], [radius*(.31-.19*t), radius*.105, radius*.021], [5, 3, 0][lod])
            anchors.append((base, axis, length))
        else:
            base = spine(.83 + .028*t)
            length = spread*(1.-.45*t)*jitter
            rise = h*(.16+.15*t)
            drop = h*(.22-.18*t)

            def rachis(f):
                return base + axis*(length*f) + UP*(rise*math.sin(f*2.1) - drop*f*f)
            steps = [10, 6, 4][lod]
            fs = [j/steps for j in range(steps+1)]
            tube(wood, [rachis(f) for f in fs], [radius*(.21*(1-f)+.022) for f in fs], [5, 3, 0][lod])
            anchors.append((base, axis, length, rise, drop))
    # At coarser levels use broader sprays over the same branches and crown volumes.
    segments = [3, 2, 1][lod]
    n = (target-2*len(wood.faces))//(2*segments)
    if n < count:
        raise ValueError(f"LOD{lod} triangle budget cannot represent this branch count")
    rng = random.Random(config["seed"]+541)
    for j in range(n):
        i = j % len(anchors)
        tile = rng.randrange(4)
        scale = config["leaf_card_set"]["scale"]
        if form == "palm":
            base, axis, length, rise, drop = anchors[i]
            cross = UP.cross(axis).normalized()
            k = j//len(anchors)
            per = (n-1-i)//len(anchors)+1
            side = (-1 if k % 2 else 1)
            f = .045+.92*((k//2+.5)/(math.ceil(per/2)))
            start = base + axis*(length*f) + UP*(rise*math.sin(f*2.1)-drop*f*f)
            blade = length*(.30*(1-f**2)+.04)*scale
            along = cross*(side*blade) + axis*(blade*.33) - UP*blade*(.35+.44*f)
            across = (axis+UP*.16).normalized()
            width = max(.035*blade, 1.75*length/per)
            strip(foliage, start, along, width, across, UP*blade*.13, tile, segments)
        elif form == "pine":
            base, axis, length = anchors[i]
            side = UP.cross(axis)
            f = rng.random()
            wing = rng.uniform(-1, 1)
            start = base + axis*length*f + side*(wing*length*.33*(1-f)) - UP*(.045*h*math.sin(math.pi*f))
            along = (axis*.62+side*(wing*.95)+UP*rng.uniform(-.16, .42)).normalized()
            size = (h*.051+length*.09)*scale*[1., 1.40, 1.95][lod]*rng.uniform(.80, 1.16)
            across = along.cross(UP).normalized()
            across = (across+UP*rng.uniform(-.8, .8)).normalized()
            strip(foliage, start, along*size, size*.43, across, UP*size*.10, tile, segments)
        else:
            tip, axis, weight = anchors[i]
            az = rng.uniform(0, TAU)
            z = rng.uniform(-1, 1)
            vec = radial(az)*math.sqrt(1-z*z)+UP*z
            start = tip + Vector((vec.x*spread*.31, vec.y*spread*.31, vec.z*h*.102))*rng.random()**.34*weight
            along = (vec+axis*.39+UP*.21).normalized()
            size = h*.085*scale*[1., 1.44, 2.04][lod]*rng.uniform(.77, 1.17)
            across = along.cross(UP).normalized()
            across = (across+UP*rng.uniform(-.70, .70)).normalized()
            strip(foliage, start, along*size, size*.39, across, UP*size*.12, tile, segments)
    return [wood.object("Bark", mats[0], True), foliage.object("Foliage", mats[1], False)]
