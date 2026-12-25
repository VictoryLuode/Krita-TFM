"""Loaded only as a temporary plugin in the disposable candidate Krita install."""
import hashlib
import json
import os
from pathlib import Path
import struct
import traceback

from krita import Krita, Extension
from PyQt5.QtCore import QTimer, QEventLoop, QByteArray, Qt
from PyQt5.QtGui import QImage
from PyQt5.QtWidgets import QApplication, QDialog, QDoubleSpinBox, QDialogButtonBox

OUT = Path(os.environ['TFM_HOST_EVIDENCE'])
REPORT = {'environment': 'live Krita 5.3 Qt5, isolated install and resource/profile', 'checks': []}
DOCUMENTS = []


def wait(ms):
    loop = QEventLoop(); QTimer.singleShot(ms, loop.quit); loop.exec_()


def check(name, condition, **details):
    REPORT['checks'].append(dict(name=name, status='passed' if condition else 'failed', **details))
    (OUT/'result.json').write_text(json.dumps(REPORT, indent=2), encoding='utf-8')
    if not condition:
        REPORT.setdefault('failures', []).append(name)


def document(depth, width=64, height=48):
    app=Krita.instance()
    doc=app.createDocument(width,height,'TFM quality '+depth,'RGBA',depth,'',120.0)
    DOCUMENTS.append(doc)
    app.activeWindow().addView(doc)
    node=doc.createNode('Fixture','paintlayer');doc.rootNode().addChildNode(node,None);doc.setActiveNode(node)
    pixels=bytearray()
    for y in range(height):
        for x in range(width):
            r,g,b,a=.2+.4*x/width,.25+.25*y/height,.3,.8
            if depth=='U8': pixels.extend(bytes(round(v*255) for v in (b,g,r,a)))
            elif depth=='U16':pixels.extend(struct.pack('<4H',*(round(v*65535) for v in (b,g,r,a))))
            else:pixels.extend(struct.pack('<4'+('e' if depth=='F16' else 'f'),r,g,b,a))
    node.setPixelData(QByteArray(bytes(pixels)),0,0,width,height);doc.refreshProjection();doc.waitForDone()
    wait(150)
    return doc,node


def native_dialog(doc, *, accept=True, value=None, filename='filter-preview.png', effect='tfm_vibrance'):
    state={}
    def handle():
        try:
            dialogs=[w for w in QApplication.topLevelWidgets() if isinstance(w,QDialog) and w.isVisible()
                     and w.findChild(QDialogButtonBox) is not None]
            if not dialogs: raise RuntimeError('native filter dialog did not open')
            dialog=dialogs[-1]
            if filename == 'filter-reopened.png':
                # Krita remembers the selected bookmark index. Last Used is row 1.
                from PyQt5.QtWidgets import QComboBox
                presets=dialog.findChild(QComboBox, 'comboBoxPresets')
                if presets is None or presets.count() < 2:
                    raise RuntimeError("Last Used preset missing")
                presets.setCurrentIndex(1)
                presets.activated[int].emit(1)
                wait(250)
            boxes=dialog.findChildren(QDoubleSpinBox)
            state['values']=[box.value() for box in boxes]
            if effect == 'tfm_bloom':
                from PyQt5.QtWidgets import QComboBox, QLabel
                mode = dialog.findChild(QComboBox, 'tfm_bloom_quick_mode')
                if mode is None or not mode.isEnabled():
                    raise RuntimeError("Missing Bloom diffusion quick preview")
                check("Bloom starts with quick preview off", mode.currentIndex() == 0)
                mode.setCurrentIndex(1)
                for n in range(40):
                    boxes[0].setValue((n+1)/100)
                    wait(3)
                pictures = []
                for index in (1, 2, 3):
                    mode.setCurrentIndex(index)
                    wait(180)
                    thumbs = [label.pixmap().toImage() for label in dialog.findChildren(QLabel, 'tfm_bloom_quick_view')
                              if label.isVisible() and label.pixmap() and label.pixmap().width()==doc.width()
                              and not label.visibleRegion().isEmpty()]
                    if not thumbs:
                        raise RuntimeError("Missing quick preview image")
                    pictures.append(thumbs[-1].copy())
                    dialog.grab().save(str(OUT/('bloom-%d.png'%index)))
                check("Bloom preview modes differ", all(pictures[i] != pictures[j]
                      for i,j in ((0,1),(0,2),(1,2))))
                check("Bloom slider settles on latest value", abs(boxes[0].value() - .40) < .001)
            if value is not None:
                if not boxes:raise RuntimeError('native parameters not found')
                boxes[0].setValue(value)
            # waitForDone requests stroke end in Krita. During preview pump Qt only.
            from PyQt5.QtWidgets import QCheckBox
            remember = dialog.findChild(QCheckBox, 'chkRememberPreset')
            if remember is not None and value is not None:
                remember.setChecked(True)
            wait(950)
            if not dialog.isVisible():
                raise RuntimeError("Filter closed while preview was active")
            state['preview']=bytes(doc.rootNode().projectionPixelData(0,0,doc.width(),doc.height()))
            dialog.grab().save(str(OUT/filename))
            box=dialog.findChild(QDialogButtonBox)
            button=box.button(QDialogButtonBox.Ok if accept else QDialogButtonBox.Cancel)
            if not button.isEnabled():
                raise RuntimeError("Filter button unavailable")
            button.click()
        except Exception:
            state['error']=traceback.format_exc()
            for widget in QApplication.topLevelWidgets():
                if isinstance(widget,QDialog):widget.reject()
        finally:state['done']=True
    QTimer.singleShot(600,handle)
    Krita.instance().action('krita_filter_'+effect).trigger()
    for _ in range(160):
        if state.get('done'):break
        wait(50)
    if 'error' in state:raise RuntimeError(state['error'])
    check('native filter dialog completed',state.get('done',False))
    doc.waitForDone();wait(250)
    return state


def run():
    try:
        app=Krita.instance()
        from tfm.filters.catalog import FILTERS
        import tfm
        check('candidate Python package loaded', str(Path(tfm.__file__).resolve()).startswith(os.environ['TFM_HOST_RESOURCE']))
        from PyQt5.QtCore import qVersion
        REPORT.update(krita=app.version(),qt=qVersion(),backend=os.getenv("TFM_BACKEND","default"),
                      probe_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
        if os.environ.get('TFM_TEST_BATCH'):
            REPORT['batch_id'] = os.environ['TFM_TEST_BATCH']
        if os.environ.get('TFM_TEST_FILES'):
            files = json.loads(Path(os.environ['TFM_TEST_FILES']).read_text(encoding="utf-8"))
            roots = dict(resource=Path(os.environ['TFM_HOST_RESOURCE']),
                         native=Path(os.environ['KRITA_PLUGIN_PATH']))
            hashes = {}
            for relative in files:
                kind, name = relative.split('/', 1)
                file = (roots[kind] / name).resolve()
                if not file.is_relative_to(roots[kind].resolve()):
                    raise ValueError('Invalid probe inventory path')
                hashes[relative] = hashlib.sha256(file.read_bytes()).hexdigest()
            REPORT['program_sha256'] = hashes
        missing=[entry['id'] for entry in FILTERS if entry['id'] not in app.filters()]
        check('all native filters registered', not missing, missing=missing, count=len(FILTERS))
        for name in ('tfm_edit','tfm_assets','tfm_color_range','tfm_image_search','krita_filter_tfm_vibrance'):
            check('action '+name,app.action(name) is not None)
        from tfm.assets import group_asset, filter_asset, archive, store
        from krita import Selection
        import threading
        for depth in ('U8','U16','F16','F32'):
            doc,node=document(depth)
            original=bytes(node.pixelData(0,0,64,48))
            filter=app.filter('tfm_vibrance');config=filter.configuration();config.setProperty('blend',0.0)
            filter.setConfiguration(config);filter.apply(node,0,0,64,48);doc.waitForDone()
            check(depth+' zero effect',bytes(node.pixelData(0,0,64,48))==original)
            config.setProperty('blend',1.0);config.setProperty('vibrance',40.0);filter.setConfiguration(config)
            # Filter.sip exposes apply as void. Verify its effect on real pixels.
            filter.apply(node,0,0,64,48)
            doc.waitForDone()
            check(depth+' applied pixels',bytes(node.pixelData(0,0,64,48))!=original)
            packed = group_asset.capture_paint(node, doc, binary=True)
            fixture = QImage(16, 16, QImage.Format_ARGB32)
            fixture.fill(Qt.red)
            asset_path = store.new_image_path(str(OUT), 'paint',depth)
            archive.save(asset_path, packed, fixture, threading.Event())
            recovered = group_asset.create_paint_layer(doc, 'Restored', store.read_sidecar(asset_path, strict=True),
                                                        doc.rootNode(),node)
            doc.waitForDone()
            check(depth+' native paint asset byte equality',
                  bytes(recovered.pixelData(0,0,64,48)) == bytes(node.pixelData(0,0,64,48))
                  and recovered.colorDepth()==depth and recovered.colorProfile()==node.colorProfile())
        doc,node=document('U8',128,96)
        original=bytes(node.pixelData(0,0,128,96))
        native_dialog(doc,accept=False,value=44,filename='filter-cancel-preview.png')
        check('cancel preview preserves pixels',bytes(node.pixelData(0,0,128,96))==original)
        preview=native_dialog(doc,value=44)
        after=bytes(node.pixelData(0,0,128,96))
        check('dialog applies changed pixels',after!=original)
        check('preview and final projection match',preview['preview']==bytes(doc.rootNode().projectionPixelData(0,0,128,96)))
        app.action('edit_undo').trigger();doc.waitForDone();wait(150)
        check('native filter undo',bytes(node.pixelData(0,0,128,96))==original)
        app.action('edit_redo').trigger();doc.waitForDone();wait(150)
        check('native filter redo',bytes(node.pixelData(0,0,128,96))==after)
        reopened=native_dialog(doc,accept=False,filename='filter-reopened.png')
        check('explicit Last Used preset restores native parameters',44 in reopened.get('values',[]), values=reopened.get('values'))
        native_dialog(doc,accept=False,effect='tfm_bloom',filename='bloom-dialog.png')
        check('cancel Bloom after slider burst',bytes(node.pixelData(0,0,128,96)) == after)
        from tfm.assets.docker import AssetLibraryDocker
        panel=AssetLibraryDocker()
        panel._tell=lambda message: check('asset operation',False,error=message)
        panel.show();wait(150)
        asset=QImage(32,24,QImage.Format_ARGB32);asset.fill(Qt.red)
        path=Path(panel._root)/'Probe';path.mkdir(parents=True,exist_ok=True);asset.save(str(path/'sample.png'))
        panel._reload('Probe');wait(250)
        previous=len(doc.rootNode().childNodes());panel._insert_rels(['Probe/sample.png'],(32,32));doc.waitForDone()
        for _ in range(100):
            if panel._pending_insert is None: break
            wait(30)
        doc.waitForDone()
        check('asset inserted into live canvas',len(doc.rootNode().childNodes())==previous+1)
        panel.grab().save(str(OUT/'asset-panel.png'))
        sel = Selection()
        sel.select(5, 7, 30, 22, 183)
        adj = doc.createFilterLayer('Local',app.filter('tfm_vibrance'),sel)
        doc.rootNode().addChildNode(adj,None)
        doc.waitForDone()
        local = bytes(adj.pixelData(0,0,128,96))
        check('local adjustment bytes', len(local)==128*96 and max(local)>0 and min(local)==0)
        payload = filter_asset.capture(adj,doc=doc,binary=True)
        asset_path = store.new_image_path(str(path),'','Local')
        archive.save(asset_path,payload,asset,threading.Event())
        copied = filter_asset.create_layer(doc,'Recovered',store.read_sidecar(asset_path,strict=True),doc.rootNode(),adj)
        doc.waitForDone()
        check('local adjustment coverage preserved',bytes(copied.pixelData(0,0,128,96))==local)
        group=doc.createGroupLayer('Group')
        doc.rootNode().addChildNode(group,None)
        child=doc.createNode('Inside','paintlayer')
        group.addChildNode(child,None)
        child.setPixelData(QByteArray(original),0,0,128,96)
        nested = doc.createGroupLayer('Nested')
        group.addChildNode(nested, None)
        sub = doc.createNode('Nested content','paintlayer')
        nested.addChildNode(sub,None)
        sub.setPixelData(QByteArray(original),0,0,128,96)
        submask=doc.createTransparencyMask('Nested mask')
        nested.addChildNode(submask,None)
        submask.setSelection(sel.duplicate())
        mask=doc.createTransparencyMask('Mask')
        group.addChildNode(mask,None)
        mask.setSelection(sel.duplicate())
        doc.waitForDone()
        payload=group_asset.capture(group,doc,binary=True)
        group_path=store.new_image_path(str(path),'','Group')
        archive.save(group_path,payload,asset,threading.Event())
        initial_children = len(doc.rootNode().childNodes())
        restored=group_asset.create_layer(doc,'Group restored',store.read_sidecar(group_path,strict=True),doc.rootNode(),group)
        doc.waitForDone()
        def describe_tree(root):
            import collections
            record = dict(name=root.name(),kind=root.type(),bounds=root.bounds().getRect(),
                          children=[describe_tree(k) for k in root.childNodes()])
            if root.type() == 'transparencymask':
                record['histogram'] = dict(collections.Counter(bytes(root.pixelData(0,0,128,96))))
            return record
        REPORT['trees'] = [describe_tree(root) for root in (group,restored)]
        masks=[n for n in restored.childNodes() if n.type()=='transparencymask']
        check('group mask coverage preserved',len(masks)==1 and bytes(masks[0].pixelData(0,0,128,96))==bytes(mask.pixelData(0,0,128,96)))
        subgroups = [n for n in restored.childNodes() if n.type()=='grouplayer']
        nested_masks = [n for n in subgroups[0].childNodes() if n.type()=='transparencymask'] if subgroups else []
        check('nested group mask coverage preserved',len(nested_masks)==1 and bytes(nested_masks[0].pixelData(0,0,128,96))==bytes(submask.pixelData(0,0,128,96)))
        doc.refreshProjection()
        doc.waitForDone()
        expected = bytes(group.projectionPixelData(0,0,128,96))
        check('group projection matches',any(expected) and expected == bytes(restored.projectionPixelData(0,0,128,96)))
        app.action('edit_undo').trigger()
        doc.waitForDone()
        wait(150)
        check('one undo removes the complete inserted group',len(doc.rootNode().childNodes()) == initial_children)
        app.action('edit_redo').trigger()
        doc.waitForDone()
        wait(150)
        check('one redo restores the complete group',len(doc.rootNode().childNodes()) == initial_children+1
              and expected == bytes(restored.projectionPixelData(0,0,128,96)))
        doc.setActiveNode(node)
        from tfm.color_range_dialog import ColorRangeDialog
        previous_groups = set(path.glob('Group*.tfmasset'))
        panel._persist_structured_asset('Probe',group,doc,
            lambda n: group_asset.capture(n,doc,binary=True),group_asset.preview_image,'Group')
        for _ in range(100):
            wait(20)
            if panel._saving is None:break
        check('async save completed',panel._saving is None and len(set(path.glob('Group*.tfmasset')) - previous_groups) == 1)
        doc.setSelection(sel.duplicate())
        doc.waitForDone()
        doc.setActiveNode(node)
        selection_before = bytes(doc.selection().pixelData(0,0,128,96))
        dialog=ColorRangeDialog(doc)
        dialog.show();wait(200)
        from PyQt5.QtGui import QMouseEvent, QKeyEvent
        from PyQt5.QtCore import QPointF, QEvent
        dialog.mask_mode.setCurrentIndex(dialog.mask_mode.findData("color"))
        dialog.picker.click()
        wait(200)
        canvas_overlay = dialog.overlay
        if canvas_overlay is None:
            raise RuntimeError("Advanced selection overlay missing")
        view = canvas_overlay.view
        to_flake, invertible = view.flakeToImageTransform().inverted()
        if not invertible:
            raise RuntimeError("Canvas transform unavailable")
        for x,y,flags in [(5,10,Qt.NoModifier),(31,20,Qt.ShiftModifier),(84,66,Qt.AltModifier)]:
            pos=view.flakeToCanvasTransform().map(to_flake.map(QPointF(x+.5,y+.5)))
            click=QMouseEvent(QEvent.MouseButtonPress,pos,Qt.LeftButton,Qt.LeftButton,flags)
            QApplication.sendEvent(canvas_overlay,click)
        wait(150)
        check("canvas sampling preserves coordinates and modifiers",
              [(int(s[3]*128),int(s[4]*96),s[5]) for s in dialog.samples]
              == [(5,10,True),(31,20,True),(84,66,False)])
        dialog.grab().save(str(OUT/'samples.png'))
        QApplication.sendEvent(dialog,QKeyEvent(QEvent.KeyPress,Qt.Key_Escape,Qt.NoModifier))
        check("escape ends sampling without closing",not dialog.picker.isChecked() and dialog.isVisible())
        dialog.mask_mode.setCurrentIndex(dialog.mask_mode.findData("luminance"))
        dialog.grow.setValue(2);dialog.feather.setValue(2);dialog.contrast.setValue(10)
        wait(250)
        dialog.grab().save(str(OUT/'range.png'))
        for i in range(50):
            dialog.threshold.setValue(i+35)
            wait(4)
        wait(300)
        check('selection slider settles on latest value',dialog._mask_key()==dialog._mask_cache_key)
        before=len(node.childNodes())
        dialog.combination.setCurrentIndex(dialog.combination.findData('add'))
        wait(250)
        combined = bytes(dialog.combined_mask('add'))
        dialog.apply_mode('add',as_mask=True,close=True)
        doc.waitForDone()
        check('real selection mask attached',len(node.childNodes())==before+1)
        check('combined mask matches preview',bytes(node.childNodes()[-1].pixelData(0,0,128,96))==combined)
        check('existing selection kept', bytes(doc.selection().pixelData(0,0,128,96))==selection_before)
        # Provider-independent host integration; remote search provider availability
        # and user-owned browser profiles are deliberately not acceptance claims.
        from quick_image_search.docker import ImageSearchDocker
        from PyQt5.QtCore import QBuffer,QIODevice
        buffer=QBuffer();buffer.open(QIODevice.WriteOnly);asset.save(buffer,'PNG');png=bytes(buffer.data())
        class Backend:
            def search(self,source,query,limit=24):return [dict(source=source,id='probe',title=query,website_url='https://local.invalid/source',thumbnail='http://local.invalid/fixture')]
            def has_more(self,source):return False
            def close(self,*args,**kwargs):pass
        search=ImageSearchDocker(browser=Backend(),cache_dir=OUT/'search-cache',user_data_dir=OUT/'search-data',downloader=lambda *a:png)
        search.show();search.search_input.setText('candidate fixture');search.search()
        for _ in range(100):
            wait(30)
            if not search.busy and not search.jobs:break
        check('search UI integrates in live host',search.grid.count()==1)
        references = Path(panel._root)/'References'
        before = set(references.glob('*.png'))
        search.grid.setCurrentRow(0)
        search.save_preview_asset(path/'sample.png',search.generation,search.grid.currentItem())
        imported = set(references.glob('*.png')) - before
        tags = store.annotations(str(next(iter(imported)))) if len(imported)==1 else {}
        check("search favorites retain title and source",
              tags.get('favorite') and tags.get('tags')=='candidate fixture'
              and tags.get('source')=='https://local.invalid/source', tags=tags)
        search.resize(280,480);search.status.setText('Long diagnostic message / 长错误信息 '*10);wait(100)
        search.grab().save(str(OUT/'search-narrow.png'))
        search.shutdown();search.close();panel.close()
        app.activeWindow().qwindow().grab().save(str(OUT/'host.png'))
        # A new document in another window must use its own placement and undo stack.
        window = app.activeWindow()
        second = app.openWindow()
        second.activate()
        wait(450)
        target, base = document('U8',180,140)
        check('second window owns new document',app.activeWindow()==second and app.activeDocument()==target)
        payload['bounds']=[0,0,128,96]
        before_count=len(target.rootNode().childNodes())
        panel._insert_one(target,second.activeView(),'from-first.png','paint',(48,36),path=group_path,
                          size=(128,96),sidecar=payload)
        target.refreshProjection()
        target.waitForDone()
        wait(300)
        placed=target.activeNode()
        # Krita clips the group projection to the destination canvas. Off-canvas
        # pixels remain available on the original paint and mask devices.
        check('cross-document group composite follows the drop position',
              placed.type()=='grouplayer' and bytes(placed.projectionPixelData(0,0,112,84))
              == bytes(group.projectionPixelData(16,12,112,84)), bounds=placed.bounds().getRect())
        def matches_shifted_pixels(a,b):
            if a.type()!=b.type():
                return False
            if a.type() in ('paintlayer','transparencymask'):
                if bytes(a.pixelData(0,0,128,96)) != bytes(b.pixelData(-16,-12,128,96)):
                    return False
            orig,shifted=a.childNodes(),b.childNodes()
            return len(orig)==len(shifted) and all(matches_shifted_pixels(c,d) for c,d in zip(orig,shifted))
        check('negative offsets keep raw paint and mask pixels',matches_shifted_pixels(group,placed))
        app.action('edit_undo').trigger()
        target.waitForDone()
        check('undo in second window keeps source',len(target.rootNode().childNodes())==before_count
              and bytes(group.projectionPixelData(0,0,128,96))==expected)
        target.setModified(False)
        window.activate()
        window.qwindow().raise_()
        wait(400)
        check('return to original window',app.activeWindow()==window)
        REPORT['status']='failed' if REPORT.get('failures') else 'passed'
    except Exception:
        REPORT['status']='failed';REPORT['error']=traceback.format_exc()
    finally:
        (OUT/'result.json').write_text(json.dumps(REPORT,indent=2),encoding='utf-8')
        for doc in DOCUMENTS:
            try:
                doc.waitForDone()
                doc.setModified(False)
            except RuntimeError:
                pass
        QTimer.singleShot(300,QApplication.instance().quit)


class Probe(Extension):
    def setup(self):
        self.started=False
        Krita.instance().notifier().windowCreated.connect(self.start)
    def createActions(self,window):pass
    def start(self,*args):
        if not self.started:
            self.started=True;QTimer.singleShot(3500,run)


Krita.instance().addExtension(Probe(Krita.instance()))
