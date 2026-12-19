"""Bake orthographic views of the velvet crown, groomed pile and lights with Blender 5.3.
blender -b --factory-startup -P framecap/tools/render_winter.py -- framecap/resources/winter 12 -6 6
The runtime mixes unlit/lit pairs so every lamp can twinkle independently.
"""
from pathlib import Path
import sys, math, random, json
from math import pi, sin, cos, sqrt, exp, radians
import bpy
from mathutils import Vector as V

out, samples, first, last = sys.argv[sys.argv.index("--")+1:]
out = Path(out).resolve()
out.mkdir(exist_ok=True, parents=True)
random.seed(272)
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.render.engine = 'CYCLES'
sc.render.film_transparent = True
sc.cycles.samples = int(samples)
sc.cycles.use_denoising = True
sc.cycles.max_bounces = 3
sc.cycles.diffuse_bounces = 2
sc.cycles.sample_clamp_indirect = 2.5
sc.render.resolution_x = 504
sc.render.resolution_y = 336
sc.render.resolution_percentage = 100
sc.render.image_settings.file_format='PNG'
sc.render.image_settings.color_mode='RGBA'
sc.render.use_persistent_data = True
sc.view_settings.view_transform = 'AgX'
sc.view_settings.look = 'AgX - Medium High Contrast'
sc.world = bpy.data.worlds.new('Winter studio')
sc.world.color = (.38,.42,.53)
sc.unit_settings.system = 'NONE'

def link(name, data):
    o=bpy.data.objects.new(name,data)
    sc.collection.objects.link(o)
    return o

def aim(obj,target):
    obj.rotation_euler=(V(target)-obj.location).to_track_quat('-Z','Y').to_euler()

def surface(name,color,rough=.65,sheen=0.,metal=0.):
    mat=bpy.data.materials.new(name)
    mat.use_nodes=True
    bs=mat.node_tree.nodes.get('Principled BSDF')
    bs.inputs['Base Color'].default_value=(*color,1.)
    bs.inputs['Roughness'].default_value=rough
    bs.inputs['Metallic'].default_value=metal
    bs.inputs['Sheen Weight'].default_value=sheen
    return mat,bs

velvet,cloth=surface('Crimson velvet',(.42,.0025,.009),.84,.22)
cloth.inputs['Specular IOR Level'].default_value=.12
cloth.inputs['Sheen Tint'].default_value=(.86,.15,.12,1)
nodes=velvet.node_tree.nodes
noise=nodes.new('ShaderNodeTexNoise')
noise.inputs['Scale'].default_value=110.
noise.inputs['Detail'].default_value=3
bump=nodes.new('ShaderNodeBump')
bump.inputs['Distance'].default_value=.45
bump.inputs['Strength'].default_value=.62
velvet.node_tree.links.new(noise.outputs['Fac'],bump.inputs['Height'])
velvet.node_tree.links.new(bump.outputs['Normal'],cloth.inputs['Normal'])
fleece,_=surface('Ivory fleece',(.82,.78,.724),.8,.28)
pile,_=surface('Fine wool',(.95,.925,.86),.8,.38)
cord,_=surface('Twisted pine flex',(.012,.035,.022),.39,.04,.22)
gold,_=surface('Brushed brass',(.65,.31,.07),.24,.02,.84)

def tube(name,fn,mat,nu=200,nv=96,closed=False):
    verts=[fn(i*2*pi/nu,j/nv) for j in range(nv+(not closed)) for i in range(nu)]
    faces=[]
    for j in range(nv):
        k=(j+1)%(nv+(not closed))
        for i in range(nu):
            ix=(i+1)%nu
            faces.append((j*nu+i,j*nu+ix,k*nu+ix,k*nu+i))
    mesh=bpy.data.meshes.new(name)
    mesh.from_pydata(verts,[],faces)
    mesh.update()
    mesh.materials.append(mat)
    mesh.polygons.foreach_set('use_smooth',[True]*len(faces))
    return link(name,mesh)

# Rings follow a soft spine bending under the weight of the pompom.
spine=[(0,0,55,46,31,0),(-1,0,73,48,33,0),(-1,0,86,42,28,8),
       (4,1,97,36,23,22),(14,2,105,29,20,40),(27,2,110,20,16,66),
       (41,1,109,14,13,100),(54,-1,101,11,10,128),(62,-6,86,8,7,151),
       (67,-13,63,2,2,166)]
def ring(t):
    x=min(t*(len(spine)-1),len(spine)-1.0000001)
    k=int(x)
    u=x-k
    a,b,c,d=[spine[min(len(spine)-1,max(0,k+i))] for i in (-1,0,1,2)]
    return [.5*(2*b0+(c0-a0)*u+(2*a0-5*b0+4*c0-d0)*u*u+
                   (3*b0-3*c0-a0+d0)*u*u*u) for a0,b0,c0,d0 in zip(a,b,c,d)]
def crown(a,t):
    x,y,z,w,h,r=ring(t)
    r=radians(r)
    flutter=.048*sin(5*a+6*t)+.039*cos(9*a-2.6*t)+.018*sin(14*a+4*t)
    crease=0
    for angle,drift,strength in [(-2.55,1.4,.17),(-1.76,-1.6,.13),(-.9,1.9,.22),
                                  (-.28,-1.2,.145),(.45,1.4,.1),(1.5,-.8,.12)]:
        d=a-(angle+drift*(t-.18))
        crease+=strength*exp((cos(d)-1)*112)
    f=1+flutter-crease+.046*sin(29*t+3*a+sin(a*4))+.02*cos(45*t-3*a)
    return V((x+w*cos(a)*cos(r)*f,y+h*sin(a)*f,z-w*cos(a)*sin(r)*f))
tube('Tailored velvet crown',crown,velvet,224,125)
def cuff(a,t):
    b=t*2*pi
    grain=.45*sin(11*a+3*b)+.3*cos(7*b+5*a)+.21*sin(19*a-6*b)
    x=(45.5+(8.4+grain)*cos(b))*cos(a)
    y=(30.7+(8.2+grain)*cos(b))*sin(a)
    z=56.7+7.6*sin(a)**2+1.4*sin(3*a+.4)+(10.3+grain)*sin(b)
    return V((x,y,z))
tube('Rolled fleece',cuff,fleece,224,52,True)
pomorigin=V((67,-14,61))
def pom(a,t):
    b=(t-.5)*pi
    r=12.8+.45*cos(6*a-4*b)+.26*sin(11*a+3*b)
    return pomorigin+V((r*cos(b)*cos(a),r*cos(b)*sin(a),r*sin(b)))
tube('Pompom',pom,fleece,90,54)

# Tapered strands follow correlated tufts, with stochastic kinks at their tips.
def groom(fn,count,mat,length,radius):
    cr=bpy.data.hair_curves.new(fn.__name__+' fibres')
    cr.add_curves([4]*count)
    cr.materials.append(mat)
    points=[]
    widths=[]
    rand=random.uniform
    for i in range(count):
        a=rand(-pi,pi)
        t=rand(.001,.999)
        if fn==pom: t=math.acos(rand(-1,1))/pi
        at=fn(a,t)
        u=(fn(a+.001,t)-at).normalized()
        v=(fn(a,t+.0001)-at).normalized()
        n=u.cross(v).normalized()
        phase=at.x*1.9+at.z*.74+sin(at.y*1.3)
        L=length*rand(.52,1.48)
        tangent=u*(.52*cos(phase)+rand(-.5,.5))+v*(.4*sin(at.y+at.z)+rand(-.5,.5))
        for j,s in enumerate((-.1,.39,.75,1.)):
            pos=at+L*(s*n+(s*s)*tangent+u*rand(-.11,.11)+v*rand(-.11,.11))
            pos.z-=.22*L*s*s
            points.extend(pos)
            widths.append(radius*(1,.94,.54,.055)[j])
    cr.attributes['position'].data.foreach_set('vector',points)
    cr.attributes.new('radius','FLOAT','POINT').data.foreach_set('value',widths)
    link(cr.name,cr)

groom(cuff,61000,pile,3.1,.105)
groom(pom,23000,pile,3.8,.107)
groom(crown,33000,velvet,1.18,.087)

def wire(name,points,thick,mat):
    data=bpy.data.curves.new(name,'CURVE')
    data.dimensions='3D'
    data.bevel_depth=thick
    data.bevel_resolution=2
    s=data.splines.new('POLY')
    s.points.add(len(points)-1)
    for p,co in zip(s.points,points): p.co=(*co,1)
    data.materials.append(mat)
    link(name,data)
def string(a):
    return V((56.2*sin(a),-41.6*cos(a),58.5+7.4*cos(a)**2+3.25*cos(5*a+.32)))
for j in (-1,1):
    wire('Twined cord',[string(a)+j*V((.17*cos(74*a),.17*cos(74*a),.17*sin(74*a)))
                        for a in [-1.83+i*.004 for i in range(916)]],.32,cord)

def orb(name,center,size,axis,mat):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=32,ring_count=16,location=center)
    ob=bpy.context.object
    ob.name=name
    ob.rotation_euler=axis.to_track_quat('Z','Y').to_euler()
    ob.scale=size
    ob.data.materials.append(mat)
    for face in ob.data.polygons: face.use_smooth=True

def light(name,kind,pos,energy,color,size):
    data=bpy.data.lights.new(name,kind)
    data.energy=energy
    data.color=color
    ob=link(name,data)
    ob.location=pos
    if kind=='AREA':
        data.size=size
        aim(ob,(5,0,75))
    else: data.shadow_soft_size=size
    return data

lamps=[]
colors=[(1,.069,.012),(1,.48,.052),(.004,.81,.36),(1,.35,.024),(.025,.25,1),(1,.027,.038),(1,.53,.14)]
for i,a in enumerate([-1.24,-.79,-.39,-.075,.246,.624,1.12]):
    start=string(a)
    axis=V((.31*sin(i*3.73+.5)+.11*sin(a),-.42,-1)).normalized()
    center=start+axis*5.
    color=colors[i]
    wire('Socket',[start,start+axis*3.1],1.18,gold)
    for k in (0,.8):
        wire('Socket rim',[start+axis*(1.2+k),start+axis*(1.55+k)],1.37,cord)
    mat,glass=surface('Blown glass',tuple(c*.68 for c in color),.155,0.,.06)
    glass.inputs['Coat Weight'].default_value=.65
    glass.inputs['Coat Roughness'].default_value=.13
    glass.inputs['Emission Color'].default_value=(*color,1)
    orb('Bulb',center,(2.24,2.24,3.),axis,mat)
    led=light('Coloured bounce','POINT',center+V((0,-.4,0)),0,color,1.8)
    led.use_shadow=False
    lamps.append((center,glass,led))
light('Softbox','AREA',(-90,-110,186),365000,(1,.905,.81),97)
light('Skylight','AREA',(115,-60,105),122000,(.74,.83,1),93)
light('Rim','AREA',(55,98,172),410000,(1,.88,.72),65)
light('Bounce','AREA',(-30,-95,-34),134000,(.83,.9,1),145)
camera=link('Camera',bpy.data.cameras.new('Lens'))
sc.camera=camera
camera.data.type='ORTHO'
camera.data.ortho_scale=168.
camera.data.clip_end=1500
# Top left of the image in mark space is (-68, -143).
meta={}
for i in range(int(first),int(last)+1):
    angle=radians(i*5.)
    right=V((cos(angle),sin(angle),0))
    forward=V((sin(angle),-cos(angle),.083)).normalized()
    up=forward.cross(right).normalized()
    target=V((0,0,87))+right*16
    camera.location=target+forward*425
    aim(camera,target)
    meta[i]=[[round((center-target).dot(right)+84,3),round(56-(center-target).dot(up),3)]
             for center,_,_ in lamps]
    for level in [0,1]:
        for _,glass,led in lamps:
            glass.inputs['Emission Strength'].default_value=.06 if not level else 4.
            led.energy=0 if not level else 330
        sc.render.filepath=str(out/f'crown-{i+6:02d}-{level}.png')
        bpy.ops.render.render(write_still=True)
(out/'lamps.json').write_text(json.dumps(meta,indent=1))
