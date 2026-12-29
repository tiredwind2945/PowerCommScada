"""Bounded PDF evidence reader. Invoked only by the isolated SCADA adapter.

No user program, URL, attachment or document action is executed. Page text is data.
The original remains authoritative; these previews are derived references.
"""
import base64
import hashlib
import json
import re
import sys
import math
import pymupdf


def layered_outline(page):
    """Trace explicit architectural CAD layers in displayed-page coordinates.

    CAD glyph strokes, hatches, dimension lines and electrical wiring are not
    walls. Rotation is applied exactly once, also to the later text anchors.
    """
    segments=[];seen=set();count=0
    matrix=page.rotation_matrix
    def point(p):
        p=pymupdf.Point(p)*matrix
        return [round(p.x,3),round(-p.y,3)]
    def add(a,b,layer):
        a,b=point(a),point(b)
        if not all(0<=p[0]<=page.rect.width and -page.rect.height<=p[1]<=0 for p in (a,b)):return
        if math.dist(a,b)<.5:return
        key=(layer,*sorted((tuple(a),tuple(b))))
        if key not in seen:seen.add(key);segments.append({'a':a,'b':b,'layer':layer})
        if len(segments)>8000:raise ValueError('architectural geometry limit')
    def accept(path):
        nonlocal count
        count+=1
        if count>200000:raise ValueError('vector path limit')
        name=path.get('layer','').upper()
        layer=('pdf:wall' if name in ('A-WALL','I-WALL','WALL','墙','墙体') else
               'pdf:door' if name in ('A-DOOR','DOOR','门') else
               'pdf:window' if name in ('A-GLAZ','A-GLAZ-CURT','WINDOW','窗') else None)
        if not layer or path.get('type') not in ('s','fs'):return
        for item in path['items']:
            if item[0]=='l':add(item[1],item[2],layer)
            elif item[0]=='re':
                r=pymupdf.Rect(item[1]);corners=[r.tl,r.tr,r.br,r.bl]
                for a,b in zip(corners,corners[1:]+corners[:1]):add(a,b,layer)
            elif item[0]=='qu':
                q=pymupdf.Quad(item[1]);corners=[q.ul,q.ur,q.lr,q.ll]
                for a,b in zip(corners,corners[1:]+corners[:1]):add(a,b,layer)
            elif item[0]=='c':
                a,b,c,d=item[1:];points=[]
                for i in range(13):
                    t=i/12;u=1-t
                    points.append([u**3*a[j]+3*u*u*t*b[j]+3*u*t*t*c[j]+t**3*d[j] for j in (0,1)])
                for a,b in zip(points,points[1:]):add(a,b,layer)
    errors=[]
    def guarded(path):
        if errors:return
        try:accept(path)
        except Exception as error:errors.append(error)
    page.get_cdrawings(callback=guarded)
    if errors:raise errors[0]
    walls=[s for s in segments if s['layer']=='pdf:wall']
    if len(walls)<12:return None
    pts=[p for s in walls for p in (s['a'],s['b'])]
    bounds=[min(p[0] for p in pts),min(p[1] for p in pts),max(p[0] for p in pts),max(p[1] for p in pts)]
    if (bounds[2]-bounds[0])*(bounds[3]-bounds[1])<page.rect.width*page.rect.height*.02:return None
    # Keep door swings/windows within the architectural envelope, allowing a
    # small margin for exterior openings, without changing any relative scale.
    margin=8
    segments=[s for s in segments if all(bounds[0]-margin<=p[0]<=bounds[2]+margin and bounds[1]-margin<=p[1]<=bounds[3]+margin for p in (s['a'],s['b']))]
    pts=[p for s in segments for p in (s['a'],s['b'])]
    bounds=[min(p[0] for p in pts),min(p[1] for p in pts),max(p[0] for p in pts),max(p[1] for p in pts)]
    return {'plan':{'schemaVersion':1,'units':'relative','bounds':bounds,
        'layers':[{'name':'pdf:source-v3','count':0}]+[{'name':l,'count':sum(s['layer']==l for s in segments)} for l in ('pdf:wall','pdf:door','pdf:window')],
        'segments':segments,'polygons':[],'texts':[],
        'warnings':['按原PDF建筑图层提取轮廓，保留相对比例；未核验现场尺寸。']},'rooms':[]}


_ocr_engine=None
def ocr_words(page, bounds):
    """Optional, offline-only OCR. Models must already be installed locally."""
    global _ocr_engine
    try:
        import cv2
        from rapidocr_onnxruntime import RapidOCR
        import numpy as np
    except ImportError:return [],'unavailable'
    if _ocr_engine is None:
        # OpenCV has its own pool, independent of ONNX and BLAS. Per-core
        # stacks and allocator arenas can exhaust the worker's 3 GiB limit.
        cv2.setNumThreads(1)
        _ocr_engine=RapidOCR(intra_op_num_threads=1,inter_op_num_threads=1)
    rect=pymupdf.Rect(bounds[0],-bounds[3],bounds[2],-bounds[1])
    scale=min(3,4000/max(rect.width,rect.height))
    pix=page.get_pixmap(matrix=pymupdf.Matrix(scale,scale),clip=rect,alpha=False)
    array=np.frombuffer(pix.samples,dtype=np.uint8).reshape(pix.height,pix.width,3)
    words=[]
    for top in range(0,pix.height,1400):
        for left in range(0,pix.width,1400):
            result,_=_ocr_engine(array[max(0,top-80):top+1480,max(0,left-80):left+1480,::-1],text_score=.8)
            for box,text,confidence in result or []:
                if confidence<.8:continue
                x0=min(p[0] for p in box)+max(0,left-80);x1=max(p[0] for p in box)+max(0,left-80)
                y0=min(p[1] for p in box)+max(0,top-80);y1=max(p[1] for p in box)+max(0,top-80)
                b=[rect.x0+x0/scale,rect.y0+y0/scale,rect.x0+x1/scale,rect.y0+y1/scale]
                if any(w[4]==text and abs(w[0]-b[0])+abs(w[1]-b[1])<8 for w in words):continue
                words.append((*b,text,0,0,0))
                if len(words)>4000:raise ValueError('OCR word budget')
    return words,'recognized'


def regularize_rooms(rooms):
    """Resolve nested inferred rectangles into simple source-ordered cells.

    Only overlapping evidence belongs to a partition; disconnected buildings
    remain separate. All cuts are straight and each cell retains its own name.
    This is schematic geometry, never a construction-boundary assertion.
    """
    parents=list(range(len(rooms)))
    def root(i):
        while parents[i]!=i:
            parents[i]=parents[parents[i]];i=parents[i]
        return i
    for i,room in enumerate(rooms):
        a=room['bounds']
        for j in range(i):
            b=rooms[j]['bounds']
            if min(a[2],b[2])-max(a[0],b[0])>2 and min(a[3],b[3])-max(a[1],b[1])>2:
                parents[root(i)]=root(j)
    clusters={}
    for i,room in enumerate(rooms):clusters.setdefault(root(i),[]).append(room)
    def partition(items,box):
        if len(items)==1:
            items[0]['bounds']=box;return
        options=[]
        for axis in (0,1):
            ordered=sorted(items,key=lambda r:(r['anchor'][axis],r['anchor'][1-axis],r['text']))
            span=max(1,box[axis+2]-box[axis])
            for index in range(1,len(ordered)):
                gap=ordered[index]['anchor'][axis]-ordered[index-1]['anchor'][axis]
                cut=round((ordered[index]['anchor'][axis]+ordered[index-1]['anchor'][axis])/20)*10
                minimum=min(36,span/len(items))
                if box[axis]+minimum<=cut<=box[axis+2]-minimum:
                    score=gap/span+.15*min(index,len(items)-index)/len(items)
                    options.append((score,axis,index,cut,ordered))
        if options:
            _,axis,index,cut,ordered=max(options,key=lambda v:(v[0],-v[1],-v[2]))
        else:
            axis=0 if box[2]-box[0]>=box[3]-box[1] else 1
            ordered=sorted(items,key=lambda r:(r['anchor'][axis],r['text']))
            index=len(items)//2;cut=box[axis]+(box[axis+2]-box[axis])*index/len(items)
        first=box.copy();second=box.copy();first[axis+2]=cut;second[axis]=cut
        partition(ordered[:index],first);partition(ordered[index:],second)
    for items in clusters.values():
        box=[min(r['bounds'][i] for r in items) if i<2 else max(r['bounds'][i] for r in items) for i in range(4)]
        partition(items,box)
    if len(rooms)==1:
        # A lone long room should not sit as a tiny strip in a full-height
        # canvas. Enlarge its schematic depth while retaining its old extent.
        a,b,c,d=rooms[0]['bounds'];depth=max(d-b,(c-a)/3)
        low=max(-536,min((b+d-depth)/2,-24-depth))
        rooms[0]['bounds']=[a,low,c,low+depth]
    return [{'text':r['text'],'bounds':r['bounds']} for r in rooms]


def schematic_outline(outline):
    """Room-level diagram, deliberately not a CAD trace or measured plan.

    Rectangular rooms are inferred only from source wall axes and room anchors.
    The frame and relative ordering follow the source; the proportions are
    normalized to the same non-metric frame as the supplied business prototype.
    """
    if not outline:return None
    plan=outline['plan'];x0,y0,x1,y1=plan['bounds'];w=x1-x0;h=y1-y0
    if w<=0 or h<=0:return None
    tolerance=min(w,h)*.035
    axes=[]
    for segment in plan['segments']:
        if segment['layer']!='pdf:wall':continue
        a,b=segment['a'],segment['b'];horizontal=abs(a[1]-b[1])<.1
        length=abs(a[0]-b[0]) if horizontal else abs(a[1]-b[1])
        if length < (w*.055 if horizontal else h*.12):continue
        pos=(a[1]+b[1])/2 if horizontal else (a[0]+b[0])/2
        start,end=sorted([a[0],b[0]] if horizontal else [a[1],b[1]])
        same=next((v for v in axes if v[0]==horizontal and abs(v[1]-pos)<=tolerance and start<=v[3]+tolerance and end>=v[2]-tolerance),None)
        if same:
            if length>same[4]:same[1]=pos;same[4]=length
            same[2]=min(same[2],start);same[3]=max(same[3],end)
        else:axes.append([horizontal,pos,start,end,length])
    def mapped(x,y):return [round((70+(x-x0)/w*820)/10)*10,round((-488+(y-y0)/h*424)/10)*10]
    rooms=[];seen=set()
    for text in plan['texts']:
        if text['layer']!='pdf:room':continue
        x,y=text['x'],text['y'];margin=min(w,h)*.08
        left=max([x0]+[p for horizontal,p,s,e,_ in axes if not horizontal and s-margin<=y<=e+margin and p<x-tolerance])
        right=min([x1]+[p for horizontal,p,s,e,_ in axes if not horizontal and s-margin<=y<=e+margin and p>x+tolerance])
        bottom=max([y0]+[p for horizontal,p,s,e,_ in axes if horizontal and s-margin<=x<=e+margin and p<y-tolerance])
        top=min([y1]+[p for horizontal,p,s,e,_ in axes if horizontal and s-margin<=x<=e+margin and p>y+tolerance])
        a,b=mapped(left,bottom),mapped(right,top)
        if b[0]-a[0]<40 or b[1]-a[1]<35:continue
        key=(*a,*b,text['text'])
        if key in seen:continue
        seen.add(key);rooms.append({'text':text['text'],'bounds':[*a,*b],'anchor':mapped(x,y)})
    if not rooms:return None
    rooms=regularize_rooms(rooms)
    # Shared edges become one single wall, with no CAD double/triple skins.
    walls=set();polygons=[];labels=[];label_boxes=[]
    def wall(a,b):walls.add(tuple(sorted((tuple(a),tuple(b)))))
    for bounds in [r['bounds'] for r in rooms]:
        a,b,c,d=bounds;corners=[[a,b],[c,b],[c,d],[a,d]]
        for p,q in zip(corners,corners[1:]+corners[:1]):wall(p,q)
    for room in rooms:
        a,b,c,d=room['bounds'];polygons.append({'points':[[a,b],[c,b],[c,d],[a,d]],'layer':'pdf:room-area'})
        # Cells no longer overlap. Centre a fitted multiline label in each
        # cell instead of dropping names to avoid the old nested-label clash.
        capacity=max(1,(c-a-8)/16);lines=[];line='';used=0
        for character in room['text']:
            advance=.6 if ord(character)<128 else 1
            if line and used+advance>capacity:lines.append(line);line='';used=0
            line+=character;used+=advance
        if line:lines.append(line)
        height=(len(lines)-1)*20+16
        if height>d-b-2:continue
        labels.append({'x':(a+c)/2,'y':(b+d)/2+(len(lines)-1)*10-5,
                       'text':'\n'.join(lines),'layer':'pdf:room'})
    merged={}
    for a,b in walls:
        horizontal=a[1]==b[1];axis=a[1] if horizontal else a[0]
        start,end=sorted((a[0],b[0]) if horizontal else (a[1],b[1]))
        merged.setdefault((horizontal,axis),[]).append((start,end))
    segments=[]
    for (horizontal,axis),intervals in sorted(merged.items()):
        spans=[]
        for start,end in sorted(intervals):
            if spans and start<=spans[-1][1]:spans[-1][1]=max(spans[-1][1],end)
            else:spans.append([start,end])
        for start,end in spans:
            segments.append({'a':[start,axis] if horizontal else [axis,start],
                             'b':[end,axis] if horizontal else [axis,end],'layer':'pdf:wall'})
    return {'plan':{'schemaVersion':1,'units':'relative','bounds':[0,-560,960,0],
                   'layers':[{'name':'pdf:schematic-v2','count':0},{'name':'pdf:compact-v1','count':0},{'name':'pdf:wall','count':len(segments)},
                             {'name':'pdf:room-area','count':len(polygons)},{'name':'pdf:room','count':len(labels)}],
                   'segments':segments,'polygons':polygons,'texts':labels,
                   'warnings':['根据原图墙轴和房间锚点规整的紧凑线框；重叠边界已简化为直角分区，不表示施工边界、实际比例或现场设备坐标。']},'rooms':rooms}


def simplify_outline(lines, rooms, width, height, curves=()):
    """Find the connected architectural body; annotation frames are not walls.

    Input coordinates are page points. Output is relative CAD coordinates with
    upward Y, not metres. No rectangle or room wall is invented from a label.
    """
    if len(lines) > 16000 or len(curves) > 4000:
        return None
    lines = [tuple(map(float, line)) for line in lines
             if len(line) == 4 and all(math.isfinite(v) for v in line)]
    if len(lines) < 4:
        return None
    parents = list(range(len(lines)))
    boxes = [(min(a,c), min(b,d), max(a,c), max(b,d)) for a,b,c,d in lines]
    def root(i):
        while parents[i] != i:
            parents[i] = parents[parents[i]]; i = parents[i]
        return i
    # Source walls commonly have two/three parallel strokes a few points apart.
    tolerance = min(width, height) * .0045
    buckets={};cell=max(width,height)/64;comparisons=0
    for i, a in enumerate(boxes):
        cells=[(x,y) for x in range(math.floor((a[0]-tolerance)/cell),math.floor((a[2]+tolerance)/cell)+1)
                    for y in range(math.floor((a[1]-tolerance)/cell),math.floor((a[3]+tolerance)/cell)+1)]
        near=set(j for key in cells for j in buckets.get(key,()))
        comparisons+=len(near)
        if comparisons>2_000_000:
            return None
        for j in near:
            b = boxes[j]
            if a[0] <= b[2]+tolerance and b[0] <= a[2]+tolerance and a[1] <= b[3]+tolerance and b[1] <= a[3]+tolerance:
                parents[root(i)] = root(j)
        for key in cells:buckets.setdefault(key,[]).append(i)
    components = {}
    for i, box in enumerate(boxes):
        components.setdefault(root(i), []).append(i)
    centers = [((r['bbox'][0]+r['bbox'][2])/2, (r['bbox'][1]+r['bbox'][3])/2) for r in rooms]
    candidates = []
    for indices in components.values():
        if len(indices) < 6:
            continue
        b = [min(boxes[i][0] for i in indices), min(boxes[i][1] for i in indices), max(boxes[i][2] for i in indices), max(boxes[i][3] for i in indices)]
        area = (b[2]-b[0])*(b[3]-b[1])
        if not width*height*.012 < area < width*height*.80:
            continue
        inside = sum(b[0] < x < b[2] and b[1] < y < b[3] for x,y in centers)
        if inside < 1:
            continue
        candidates.append((inside, len(indices), b))
    if not candidates:
        return None
    _, _, bounds = max(candidates)
    x0,y0,x1,y1 = bounds
    # Keep disconnected window/door strokes within the same architectural body.
    body = [line for line, b in zip(lines,boxes) if x0-.1 <= b[0] and b[2] <= x1+.1 and y0-.1 <= b[1] and b[3] <= y1+.1]
    axes = []
    for a,b,c,d in body:
        horizontal = abs(b-d) < .1
        axes.append([horizontal, (b+d)/2 if horizontal else (a+c)/2, min(a,c) if horizontal else min(b,d), max(a,c) if horizontal else max(b,d)])
    merged = []
    for axis in sorted(axes,key=lambda a: -(a[3]-a[2])):
        same = next((m for m in merged if m[0] == axis[0] and abs(m[1]-axis[1]) <= tolerance
                     and min(m[3],axis[3])-max(m[2],axis[2]) >= .8*min(m[3]-m[2],axis[3]-axis[2])), None)
        if same is None:
            merged.append(axis)
        else:
            same[1] = (same[1]+axis[1])/2; same[2] = min(same[2],axis[2]); same[3] = max(same[3],axis[3])
    if len(merged) > 2500:
        return None
    segments = []
    for horizontal, pos, start, end in merged:
        a,b = ([start,-pos],[end,-pos]) if horizontal else ([pos,-start],[pos,-end])
        segments.append({'a':a,'b':b,'layer':'pdf:wall'})
    for curve in curves:
        if len(curve) != 4 or not all(x0 <= x <= x1 and y0 <= y <= y1 for x,y in curve):
            continue
        a,b,c,d = curve
        extent = max(max(p[0] for p in curve)-min(p[0] for p in curve),max(p[1] for p in curve)-min(p[1] for p in curve))
        quarter = (abs(a[0]-b[0]) < .1 and abs(c[1]-d[1]) < .1) or (abs(a[1]-b[1]) < .1 and abs(c[0]-d[0]) < .1)
        if not quarter or not 12 <= extent <= min(width,height)*.12:
            continue
        points=[]
        for i in range(13):
            t=i/12;u=1-t
            points.append([u*u*u*a[0]+3*u*u*t*b[0]+3*u*t*t*c[0]+t*t*t*d[0],-(u*u*u*a[1]+3*u*u*t*b[1]+3*u*t*t*c[1]+t*t*t*d[1])])
        segments.extend({'a':a,'b':b,'layer':'pdf:door'} for a,b in zip(points,points[1:]))
    texts=[];zones=[]
    for room, (x,y) in zip(rooms,centers):
        if not x0 < x < x1 or not y0 < y < y1:
            continue
        texts.append({'x':x,'y':-y,'text':room['text'],'layer':'pdf:room'})
        left=max([x0]+[p for h,p,s,e in merged if not h and s <= y <= e and p < x])
        right=min([x1]+[p for h,p,s,e in merged if not h and s <= y <= e and p > x])
        top=max([y0]+[p for h,p,s,e in merged if h and s <= x <= e and p < y])
        bottom=min([y1]+[p for h,p,s,e in merged if h and s <= x <= e and p > y])
        zones.append({'text':room['text'],'bounds':[left,-bottom,right,-top]})
    if len(segments)>8000:
        return None
    all_points=[v for s in segments for v in (s['a'],s['b'])]+[[t['x'],t['y']] for t in texts]
    plan_bounds=[min(p[0] for p in all_points),min(p[1] for p in all_points),max(p[0] for p in all_points),max(p[1] for p in all_points)]
    return {'plan':{'schemaVersion':1,'units':'relative','layers':[{'name':name,'count':sum(s['layer']==name for s in segments)+sum(t['layer']==name for t in texts)} for name in ('pdf:wall','pdf:door','pdf:room')],
                    'segments':segments,'polygons':[],'texts':texts,'bounds':plan_bounds,'warnings':['PDF建筑轮廓自动提取；相对绘图坐标，未核验现场尺寸。']},'rooms':zones}


def extract_outline(page, rooms):
    lines=[];curves=[];count=0;overflow=False
    width,height=page.rect.width,page.rect.height
    def accept(path):
        nonlocal count,overflow
        count += 1
        if count > 200000:
            raise ValueError('vector path limit')
        rect=path.get('rect')
        if path.get('type') != 's' or not rect or rect[2] < 0 or rect[0] > width or rect[3] < 0 or rect[1] > height:
            return
        for item in path['items']:
            if item[0] == 'l':
                a,b=item[1],item[2]
                if min(a[0],b[0]) < 0 or max(a[0],b[0]) > width or min(a[1],b[1]) < 0 or max(a[1],b[1]) > height:
                    continue
                if max(abs(a[0]-b[0]),abs(a[1]-b[1])) < max(8,min(width,height)*.005) or min(abs(a[0]-b[0]),abs(a[1]-b[1])) > .1:
                    continue
                if len(lines) < 16000: lines.append([a[0],a[1],b[0],b[1]])
                else: overflow=True
            elif item[0] == 'c' and len(curves) < 4000:
                curves.append([list(p) for p in item[1:]])
    # A callback avoids retaining millions of off-page CAD/hatch primitives.
    page.get_cdrawings(callback=accept)
    return None if overflow else simplify_outline(lines,rooms,width,height,curves)


def shared_cad_model(document, count):
    """Reuse a shared, translation-only CAD form instead of parsing it 21 times.

    Only the explicitly verified two-form crop wrapper is eligible. Other PDFs
    retain the ordinary bounded per-page reader. The source file is never saved.
    """
    master=None;rects=[]
    def array(xref,key):
        kind,value=document.xref_get_key(xref,key)
        return [float(v) for v in re.findall(r'[-+]?(?:\d*\.\d+|\d+)(?:[eE][-+]?\d+)?',value)] if kind=='array' else None
    for i in range(count):
        rects.append(None)
        page=document[i];objects=page.get_xobjects();roots=[o for o in objects if o[2]==0]
        if page.rotation or len(objects)!=2 or len(roots)!=1:continue
        root=roots[0];children=[o for o in objects if o[2]==root[0]]
        if len(children)!=1:continue
        child=children[0];bbox=array(root[0],'BBox');matrix=array(root[0],'Matrix')
        if not bbox or len(bbox)!=4 or not matrix or len(matrix)!=6:continue
        expected=[1,0,0,1,-bbox[0],-bbox[1]]
        if any(abs(a-b)>.02 for a,b in zip(matrix,expected)):continue
        if abs(page.rect.width-(bbox[2]-bbox[0]))>.1 or abs(page.rect.height-(bbox[3]-bbox[1]))>.1:continue
        contents=b' '.join(document.xref_stream(x) for x in page.get_contents()).split()
        if contents!=[b'q',b'/'+root[1].encode(),b'Do',b'Q'] or document.xref_stream(root[0]).split()!=[b'/'+child[1].encode(),b'Do']:continue
        if master is None:master=child[0]
        if master!=child[0]:continue
        rects[-1]=bbox
    if sum(b is not None for b in rects)<2:return None
    bounds=array(master,'BBox');matrix=array(master,'Matrix')
    if not bounds or len(bounds)!=4 or bounds[:2]!=[0,0] or matrix not in (None,[1,0,0,1,0,0]):return None
    width,height=bounds[2:]
    if not 0<width<100000 or not 0<height<100000:return None
    proxy=document.new_page(width=width,height=height)
    document.xref_set_key(proxy.xref,'Resources',f'<</XObject<</master {master} 0 R>>>>')
    stream=document.get_new_xref();document.update_object(stream,'<<>>');document.update_stream(stream,b'/master Do');proxy.set_contents(stream)
    display=proxy.get_displaylist();words=pymupdf.TextPage(display.get_textpage()).extractWORDS()
    return {'page':proxy,'display':display,'words':words,'rects':[pymupdf.Rect(b[0],height-b[3],b[2],height-b[1]) if b else None for b in rects]}


def shared_outlines(page, frames):
    lines=[[] for _ in frames];curves=[[] for _ in frames];over=set();count=0
    def accept(path):
        nonlocal count
        count+=1
        if count>200000:raise ValueError('vector path limit')
        box=path.get('rect')
        if path.get('type')!='s' or not box:return
        near=[i for i,(rect,_) in enumerate(frames) if box[0]<=rect.x1 and box[2]>=rect.x0 and box[1]<=rect.y1 and box[3]>=rect.y0]
        if not near:return
        for item in path['items']:
            if item[0]=='l':
                a,b=item[1:];length=max(abs(a[0]-b[0]),abs(a[1]-b[1]))
                if length<8 or min(abs(a[0]-b[0]),abs(a[1]-b[1]))>.1:continue
                for i in near:
                    rect,_=frames[i]
                    if length<min(rect.width,rect.height)*.005 or not (rect.x0<=min(a[0],b[0]) and max(a[0],b[0])<=rect.x1 and rect.y0<=min(a[1],b[1]) and max(a[1],b[1])<=rect.y1):continue
                    if len(lines[i])>=16000:over.add(i);continue
                    lines[i].append([a[0]-rect.x0,a[1]-rect.y0,b[0]-rect.x0,b[1]-rect.y0])
            elif item[0]=='c':
                for i in near:
                    rect,_=frames[i]
                    if len(curves[i])<4000 and all(rect.x0<=p[0]<=rect.x1 and rect.y0<=p[1]<=rect.y1 for p in item[1:]):curves[i].append([[p[0]-rect.x0,p[1]-rect.y0] for p in item[1:]])
    page.get_cdrawings(callback=accept)
    return [None if i in over else simplify_outline(lines[i],rooms,rect.width,rect.height,curves[i]) for i,(rect,rooms) in enumerate(frames)]


def read_document(path):
    document = pymupdf.open(path)
    if document.needs_pass or not 1 <= len(document) <= 64:
        raise ValueError("encrypted PDF or page limit")
    count=len(document);titles = {page: title for _, title, page in document.get_toc()}
    shared=shared_cad_model(document,count)
    evidence = []
    text_budget = 0
    for number in range(1,count+1):
        page=document[number-1]
        if shared and shared['rects'][number-1] is not None:
            rect=shared['rects'][number-1]
            words=[(w[0]-rect.x0,w[1]-rect.y0,w[2]-rect.x0,w[3]-rect.y0,*w[4:]) for w in shared['words'] if rect.x0<=(w[0]+w[2])/2<=rect.x1 and rect.y0<=(w[1]+w[3])/2<=rect.y1]
            # Master-form text grouping can span a crop boundary. For sheets
            # without a descriptive bookmark, retain the page's own grouping
            # so that an automatic title/room decision does not lose a sheet.
            if not re.search(r'平面|布置|预埋|户外|说明|材料表|大样|系统图|总览|总图',titles.get(number,'')):
                words=page.get_text('words')
        else:words = page.get_text("words")
        architecture=layered_outline(page)
        text_method='embedded'
        if architecture:
            # Native PDF text uses unrotated coordinates, raster OCR uses the
            # displayed page. Export one coordinate frame for both consumers.
            words=[(*list(pymupdf.Rect(w[:4])*page.rotation_matrix),*w[4:]) for w in words]
            if len(words)<8:words,text_method=ocr_words(page,architecture['plan']['bounds'])
        text_budget += sum(len(w[4]) for w in words)
        if text_budget > 2_000_000 or len(words) > 20000:
            raise ValueError("text limit")
        text = "".join(w[4] for w in words)
        title = titles.get(number, "")
        # Actual drawing titles outrank explanations, detail sheets and overviews.
        title_hits = re.findall(r"[^。\n]{0,45}(?:平面图|布置图|布置示意图|预埋安装示意图)", text)
        title_score = bool(re.search(r"平面|布置|预埋|户外", title))
        negative = bool(re.search(r"说明|材料表|大样|系统图|总览|总图", title))
        score = 5 * title_score + 2 * bool(title_hits) - 8 * negative
        if architecture and not negative:score=max(score,3)
        rooms = []
        for word in words:
            value = re.sub(r"\s+", "", word[4]).strip("（）()")
            if 2 <= len(value) <= 24 and re.search(r"(?:室|间|房)$", value) and not re.search(r"安装|控制器|设备名称|说明|根据", value):
                rooms.append({"text": value, "bbox": list(word[:4])})
        if rooms:
            score += 1
        # A unique generic device name in a legend/material schedule is not an
        # installed instance. Exclude conservative regions below those titles;
        # missing an anchor is preferable to positioning equipment in a table.
        excluded = []
        for marker in words:
            if re.fullmatch(r"(?:设备)?材料表|设备清册|设备表|图例|图例说明", re.sub(r"\s+", "", marker[4])):
                left = max(0, marker[0] - page.rect.width * .10)
                right = min(page.rect.width, marker[2] + page.rect.width * .15)
                following = [w[1] for w in words if marker[3] < w[1]
                             and left <= w[0] <= right
                             and re.fullmatch(r"(?:设计|施工|安装)?说明[:：]?|注[:：]?", w[4])]
                bottom = min(following, default=marker[3] + page.rect.height * .30)
                excluded.append((left, marker[1], right, min(page.rect.height, bottom)))
        def anchor_eligible(word):
            x, y = (word[0] + word[2]) / 2, (word[1] + word[3]) / 2
            return not any(x0 <= x <= x1 and y0 <= y <= y1 for x0, y0, x1, y1 in excluded)
        evidence.append({"number": number, "title": title, "score": score,
                         "widthPt": page.rect.width, "heightPt": page.rect.height,
                         "rooms": rooms[:256], "words": [{"text": w[4], "bbox": list(w[:4]), "anchorEligible": anchor_eligible(w)} for w in words],
                         "detectedTitles": title_hits[:8],"textMethod":text_method,"architecture":architecture})
    # Selection is automatic and records the actual evidence. Never silently
    # pick a page just because it is the first page of the file.
    selected = sorted((p for p in evidence if p["score"] >= 3), key=lambda p: (-p["score"], p["number"]))[:8]
    selected.sort(key=lambda p: p["number"])
    shared_indices=[i for i,p in enumerate(selected) if shared and shared['rects'][p['number']-1] is not None]
    outlines=dict(zip(shared_indices,shared_outlines(shared['page'],[(shared['rects'][selected[i]['number']-1],selected[i]['rooms']) for i in shared_indices]))) if shared_indices else {}
    pages = []
    for index,item in enumerate(selected):
        page = document[item["number"] - 1]
        scale = min(1600 / page.rect.width, 1200 / page.rect.height, 2)
        pix = shared['display'].get_pixmap(matrix=pymupdf.Matrix(scale*.998,scale*.998),clip=shared['rects'][item['number']-1],alpha=False) if index in outlines else page.get_pixmap(matrix=pymupdf.Matrix(scale, scale), alpha=False)
        raw = pix.tobytes("jpeg", jpg_quality=82)
        if len(raw) > 750000:
            raise ValueError("preview size limit")
        pages.append({**{k:v for k,v in item.items() if k!='architecture'}, "width": pix.width, "height": pix.height,
                      "imageBase64": base64.b64encode(raw).decode("ascii"),
                      "imageSha256": hashlib.sha256(raw).hexdigest()})
        outline=outlines[index] if index in outlines else extract_outline(page,item['rooms'])
        if outline and not page.rotation and not item['architecture']:
            pages[-1]['sourceOutlinePlan']=outline['plan']
        outline=schematic_outline(outline)
        if outline:
            pages[-1]['outlinePlan']=outline['plan'];pages[-1]['outlineRooms']=outline['rooms']
        if item['architecture']:
            source=item['architecture']['plan'];b=source['bounds']
            labels=[]
            for room in item['rooms']:
                r=room['bbox'];x=(r[0]+r[2])/2;y=-(r[1]+r[3])/2
                if b[0]<=x<=b[2] and b[1]<=y<=b[3]:labels.append({'x':x,'y':y,'text':room['text'],'layer':'pdf:room'})
            source['texts']=labels;source['layers'].append({'name':'pdf:room','count':len(labels)})
            if item['textMethod']=='unavailable':source['warnings'].append('本机未配置OCR，转曲文字无法识别；设备保留待定位。')
            pages[-1]['sourceOutlinePlan']=source
    result = {"schemaVersion": 1, "pageCount": count, "pages": pages,
              "pageEvidence": [{k: p[k] for k in ("number", "title", "score", "detectedTitles")} for p in evidence]}
    document.close()
    return result


if __name__ == "__main__":
    result = json.dumps(read_document(sys.argv[1]), ensure_ascii=False, separators=(",", ":")).encode()
    if len(result) > 8 * 1024 * 1024:
        raise ValueError("output size limit")
    with open(sys.argv[2], "xb") as destination:
        destination.write(result)
