"""Pure geometry checks; the real PDF reader is validated separately in isolation."""
import importlib.util
from pathlib import Path
import sys
import types
import unittest

try:
    import pymupdf
except ImportError:
    sys.modules['pymupdf'] = types.SimpleNamespace()
spec=importlib.util.spec_from_file_location('outline_worker',Path(__file__).resolve().parents[2]/'server/integration/cad/pdf_structure_worker.py')
worker=importlib.util.module_from_spec(spec);spec.loader.exec_module(worker)

class OutlineGeometryTest(unittest.TestCase):
    def test_explicit_layers_preserve_rotation_and_reject_cad_glyphs(self):
        if not hasattr(worker.pymupdf,'Matrix'):self.skipTest('PyMuPDF required for display-frame geometry')
        class Page:
            rect=worker.pymupdf.Rect(0,0,300,200)
            rotation_matrix=worker.pymupdf.Matrix(0,1,-1,0,300,0)
            def get_cdrawings(self,callback):
                for x in range(20,141,10):
                    callback({'layer':'A-Wall','type':'s','items':[('l',(x,30),(x,200))]})
                callback({'layer':'A-WALL-PATT','type':'s','items':[('l',(0,0),(200,300))]})
                callback({'layer':'tk','type':'s','items':[('l',(0,0),(200,300))]})
        result=worker.layered_outline(Page())
        self.assertEqual(len(result['plan']['segments']),13)
        self.assertEqual(result['plan']['bounds'],[100,-140,270,-20])
        self.assertIn('pdf:source-v3',[l['name'] for l in result['plan']['layers']])
        self.assertEqual(result['rooms'],[])

    def test_schematic_merges_wall_skins_and_removes_internal_equipment_lines(self):
        segments=[]
        def line(a,b):segments.append({'a':a,'b':b,'layer':'pdf:wall'})
        for y in (0,1,100,101):line([0,y],[200,y])
        for x in (0,1,100,101,200,201):line([x,0],[x,100])
        for x in range(20,80,4):line([x,20],[x+2,20])
        result=worker.schematic_outline({'plan':{'bounds':[0,0,201,101],'segments':segments,
            'texts':[{'x':50,'y':50,'text':'控制室','layer':'pdf:room'},
                     {'x':150,'y':50,'text':'设备室','layer':'pdf:room'}]}})
        self.assertEqual(result['plan']['bounds'],[0,-560,960,0])
        self.assertEqual(result['plan']['units'],'relative')
        self.assertEqual(len(result['rooms']),2)
        self.assertLessEqual(len(result['plan']['segments']),9)
        self.assertEqual({t['text'] for t in result['plan']['texts']},{'控制室','设备室'})
        self.assertIn('pdf:schematic-v2',[l['name'] for l in result['plan']['layers']])
        self.assertIn('pdf:compact-v1',[l['name'] for l in result['plan']['layers']])
    def test_nested_room_evidence_becomes_non_overlapping_straight_cells(self):
        rooms=[{'text':'控制室','bounds':[100,-300,500,-100],'anchor':[200,-150]},
               {'text':'设备室','bounds':[100,-300,500,-100],'anchor':[400,-220]},
               {'text':'泵房','bounds':[650,-250,850,-100],'anchor':[750,-180]}]
        result=worker.regularize_rooms(rooms)
        self.assertEqual({r['text'] for r in result},{'控制室','设备室','泵房'})
        for i,a in enumerate(result):
            self.assertLess(a['bounds'][0],a['bounds'][2]);self.assertLess(a['bounds'][1],a['bounds'][3])
            for b in result[:i]:
                overlap=max(0,min(a['bounds'][2],b['bounds'][2])-max(a['bounds'][0],b['bounds'][0]))*max(0,min(a['bounds'][3],b['bounds'][3])-max(a['bounds'][1],b['bounds'][1]))
                self.assertEqual(overlap,0)
        self.assertEqual(result[2]['bounds'],[650,-250,850,-100])
    def test_small_labels_remain_readable_and_extra_enclosing_frame_is_removed(self):
        segments=[{'a':a,'b':b,'layer':'pdf:wall'} for a,b in [([0,0],[200,0]),([200,0],[200,100]),([200,100],[0,100]),([0,100],[0,0]),([100,0],[100,100])]]
        result=worker.schematic_outline({'plan':{'bounds':[0,0,200,100],'segments':segments,'texts':[{'x':50,'y':50,'text':'安全工器具室','layer':'pdf:room'},{'x':150,'y':50,'text':'35V站用变室','layer':'pdf:room'}]}})
        self.assertEqual({t['text'].replace('\n','') for t in result['plan']['texts']},{'安全工器具室','35V站用变室'})
        self.assertEqual(len(result['plan']['segments']),5)
    def test_schematic_requires_room_and_source_geometry(self):
        self.assertIsNone(worker.schematic_outline(None))
        self.assertIsNone(worker.schematic_outline({'plan':{'bounds':[0,0,0,10]}}))
        self.assertIsNone(worker.schematic_outline({'plan':{'bounds':[0,0,100,100],'segments':[],'texts':[]}}))
    def test_architecture_excludes_paper_frame_dimensions_and_material_table(self):
        walls=[[100,100,900,100],[900,100,900,500],[900,500,100,500],[100,500,100,100],
               [500,100,500,350],[500,400,500,500],[100,100,300,100],[700,500,900,500]]
        annotations=[[0,0,1000,0],[1000,0,1000,600],[1000,600,0,600],[0,600,0,0],
                     [100,40,900,40],[100,60,900,60],[100,40,100,60],[900,40,900,60],
                     [920,150,990,150],[990,150,990,450],[990,450,920,450],[920,450,920,150]]
        rooms=[{'text':'控制室','bbox':[230,230,270,260]},{'text':'设备室','bbox':[680,230,730,260]}]
        result=worker.simplify_outline(walls+annotations,rooms,1000,600)
        self.assertEqual(result['plan']['bounds'],[100,-500,900,-100])
        self.assertEqual([t['text'] for t in result['plan']['texts']],['控制室','设备室'])
        self.assertEqual(result['plan']['units'],'relative')
        self.assertTrue(all(s['layer']=='pdf:wall' for s in result['plan']['segments']))
        self.assertEqual(result,worker.simplify_outline(walls+annotations,rooms,1000,600))
    def test_names_without_wall_evidence_do_not_create_rooms_or_geometry(self):
        self.assertIsNone(worker.simplify_outline([], [{'text':'设备室','bbox':[0,0,10,10]}],1000,600))
        self.assertIsNone(worker.simplify_outline([[0,0,10,10]]*16001,[],1000,600))

if __name__=='__main__':unittest.main()
