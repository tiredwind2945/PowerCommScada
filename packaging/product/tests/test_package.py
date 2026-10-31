import io
import json
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch

from fixtures import make_package, package, update_manifest


class PackageTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)/'source'
        make_package(self.root)

    def declare_web(self):
        (self.root/'web').mkdir(exist_ok=True)
        (self.root/'web').chmod(0o755)
        (self.root/'web/index.html').write_text('legacy fixture')
        (self.root/'web/index.html').chmod(0o644)
        import hashlib
        info = {'schemaVersion':'1','webContractVersion':'1','hostKind':'forwardLocal',
                'documentRoutes':['/','/login'],'modules':['acquisition'],
                'assets':[{'url':'/index.html','mimeType':'text/html; charset=utf-8',
                           'sha256':hashlib.sha256((self.root/'web/index.html').read_bytes()).hexdigest()}]}
        (self.root/'web/web-build.json').write_text(json.dumps(info))
        (self.root/'web/web-build.json').chmod(0o644)
        outer = package.load_json_object(self.root/'manifest.json')
        outer['build']['webHostContractVersion']='1'
        outer['build']['layoutVersion']=1
        outer['files']['web/index.html']={'components':['Forward']}
        outer['files']['web/web-build.json']={'components':['Forward']}
        (self.root/'manifest.json').write_text(json.dumps(outer))
        update_manifest(self.root)
        return info

    def test_declared_installed_web_contract_is_validated_beyond_outer_hashes(self):
        info = self.declare_web()
        package.verify_package(self.root,False)
        for field,value in [('hostKind','scada'),('webContractVersion','2'),('documentRoutes',['/','/ops']),('modules',['identity']),('modules',['acquisition','acquisition'])]:
            with self.subTest(field=field):
                changed={**info,field:value}
                (self.root/'web/web-build.json').write_text(json.dumps(changed))
                update_manifest(self.root)
                with self.assertRaises(ValueError): package.verify_package(self.root,False)

    def test_installed_web_entry_mime_must_match_service_startup(self):
        info=self.declare_web()
        info['assets'][0]['mimeType']='application/json'
        (self.root/'web/web-build.json').write_text(json.dumps(info))
        update_manifest(self.root)
        with self.assertRaisesRegex(ValueError,'MIME'): package.verify_package(self.root,False)

    def test_installed_web_stale_inner_digest_is_rejected(self):
        self.declare_web()
        (self.root/'web/index.html').write_text('changed content')
        update_manifest(self.root)
        with self.assertRaisesRegex(ValueError,'digest'):
            package.verify_package(self.root,False)

    def test_all_source_hashes_are_checked_even_for_one_selected_component(self):
        (self.root/'lib/libscada.so').write_text('tampered')
        with self.assertRaisesRegex(ValueError,'wrong-size|checksum'):
            package.verify_package(self.root,False,['Forward'])

    def test_missing_component_ownership_and_unlisted_files_are_rejected(self):
        manifest = json.loads((self.root/'manifest.json').read_text())
        manifest['files']['bin/powercommscada-server']['components']=['Forward']
        (self.root/'manifest.json').write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError,'different component'):
            package.verify_package(self.root,False)
        make = self.root/'extra'
        make.write_text('unlisted')
        make.chmod(0o644)
        manifest['files']['bin/powercommscada-server']['components']=['Scada']
        (self.root/'manifest.json').write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError,'not covered'):
            package.verify_package(self.root,False)

    def test_links_and_unsafe_modes_are_rejected(self):
        (self.root/'linked').symlink_to('/etc/passwd')
        with self.assertRaises(ValueError): package.verify_package(self.root,False)
        (self.root/'linked').unlink()
        (self.root/'bin/powercomm-forwarderd').chmod(0o777)
        with self.assertRaises(ValueError): package.verify_package(self.root,False)

    def test_archive_traversal_link_and_duplicate_are_rejected(self):
        for kind in ('traversal','link','duplicate'):
            archive = Path(self.temporary.name)/(kind+'.tar.gz')
            with tarfile.open(archive,'w:gz') as stream:
                item = tarfile.TarInfo('../outside' if kind=='traversal' else 'file')
                item.mode=0o644
                if kind=='link':
                    item.type=tarfile.SYMTYPE; item.linkname='/etc/passwd'
                    stream.addfile(item)
                else:
                    item.size=1; stream.addfile(item,io.BytesIO(b'x'))
                    if kind=='duplicate': stream.addfile(item,io.BytesIO(b'x'))
            destination=Path(self.temporary.name)/kind
            destination.mkdir()
            with self.subTest(kind=kind),self.assertRaises(ValueError):
                package.extract_package(archive,destination)
        self.assertFalse((Path(self.temporary.name)/'outside').exists())

    def test_runtime_rejects_dependency_owned_only_by_another_component(self):
        binary=self.root/'bin/powercomm-forwarderd'
        binary.write_bytes(b'\x7fELFfixture')
        manifest=update_manifest(self.root)
        result=type('Result',(),{'stdout':f'libscada.so => {self.root}/lib/libscada.so (0x123)\n'})()
        with patch.object(package.subprocess,'run',return_value=result),self.assertRaisesRegex(ValueError,'undeclared'):
            package.verify_runtime(self.root,manifest,{'Forward'})

    def test_legacy_manifest_is_not_silently_installed(self):
        manifest=json.loads((self.root/'manifest.json').read_text())
        manifest.update(schemaVersion=1,product='PowerCommForwarder')
        (self.root/'manifest.json').write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError,'legacy'):
            package.verify_package(self.root,False)

    def test_exclusive_artifacts_cannot_be_given_to_both_components(self):
        original=package.load_json_object(self.root/'manifest.json')
        for name in ('bin/powercommscada-server','bin/powercomm-forwarderd',
                     'share/powercomm/product/templates/powercomm-scada.service.in',
                     'share/powercomm/product/templates/powercomm-forwarder.service.in'):
            with self.subTest(name=name):
                manifest=json.loads(json.dumps(original))
                manifest['files'][name]['components']=['Forward','Scada']
                (self.root/'manifest.json').write_text(json.dumps(manifest))
                with self.assertRaisesRegex(ValueError,'Exclusive'):
                    package.verify_package(self.root,False,['Forward'])

    def test_strict_json_rejects_duplicates_nonobjects_and_nonfinite_numbers(self):
        for content in ('[]','null','{"x":1,"x":2}', '{"nested":{"x":1,"x":2}}',
                        '{"x":NaN}', '{"x":Infinity}', '{"x":1e999}'):
            with self.subTest(content=content):
                (self.root/'manifest.json').write_text(content)
                with self.assertRaises(ValueError): package.verify_package(self.root,False)

    def test_metadata_primitive_types_and_compatibility_pairs_are_checked(self):
        original=package.load_json_object(self.root/'manifest.json')
        for field,value in (('layoutVersion',True),('layoutVersion','1'),('configuration',[])):
            with self.subTest(field=field,value=value):
                manifest=json.loads(json.dumps(original)); manifest['build'][field]=value
                (self.root/'manifest.json').write_text(json.dumps(manifest))
                with self.assertRaises(ValueError): package.verify_package(self.root,False)
        for status,verified in (('development-evidence',True),('verified',False),('verified',1),([],False)):
            with self.subTest(status=status,verified=verified):
                manifest=json.loads(json.dumps(original))
                manifest['compatibility'].update(status=status,releaseCompatibilityVerified=verified)
                (self.root/'manifest.json').write_text(json.dumps(manifest))
                with self.assertRaises(ValueError): package.verify_package(self.root,False)

    def test_source_provenance_requires_revision_dirty_and_working_digest(self):
        original=package.load_json_object(self.root/'manifest.json')
        for field,value in (('revision','bad'),('dirty',1),('workingDiffSha256','bad')):
            with self.subTest(field=field):
                manifest=json.loads(json.dumps(original)); manifest['sources']['product'][field]=value
                (self.root/'manifest.json').write_text(json.dumps(manifest))
                with self.assertRaisesRegex(ValueError,'provenance'): package.verify_package(self.root,False)

    def test_selected_manifest_requires_original_digest(self):
        manifest=package.load_json_object(self.root/'manifest.json')
        manifest['components']=['Forward']; manifest['requiredFiles'].pop('Scada')
        for name,metadata in list(manifest['files'].items()):
            if 'Forward' not in metadata['components']:
                (self.root/name).unlink(); del manifest['files'][name]
            else: metadata['components']=['Forward']
        (self.root/'manifest.json').write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError,'source manifest digest'): package.verify_package(self.root,False)
        manifest['sourceManifestSha256']='a'*64
        (self.root/'manifest.json').write_text(json.dumps(manifest))
        package.verify_package(self.root,False)

    def test_control_characters_in_package_paths_are_rejected(self):
        for name in ('bin/a\n','bin/a\r','bin/a\t','bin/a\x1f','bin/a\x7f'):
            with self.subTest(name=name),self.assertRaises(ValueError): package.safe_relative(name)

    def test_scada_only_libraries_cannot_be_shared_with_forward(self):
        for name in ('libQt6HttpServer.so.6','libmysqlclient.so.21','libmariadb.so.3'):
            with self.subTest(name=name):
                manifest=package.load_json_object(self.root/'manifest.json')
                path=self.root/'lib'/name; path.write_text('library'); path.chmod(0o644)
                manifest['files']['lib/'+name]={'components':['Forward','Scada']}
                (self.root/'manifest.json').write_text(json.dumps(manifest)); update_manifest(self.root)
                with self.assertRaisesRegex(ValueError,'Exclusive'): package.verify_package(self.root,False,['Forward'])
                manifest=package.load_json_object(self.root/'manifest.json')
                manifest['files']['lib/'+name]['components']=['Scada']
                (self.root/'manifest.json').write_text(json.dumps(manifest))
                package.verify_package(self.root,False,['Forward'])


if __name__=='__main__': unittest.main()
