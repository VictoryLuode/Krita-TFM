import importlib
from pathlib import Path
import sys
import types
import json

import pytest
from qt_test_binding import QApplication, QDockWidget, QTest, Qt
from test_asset_thumbnails import save, wait_for
from qt_test_binding import QMimeData


@pytest.fixture
def assets(tmp_path,monkeypatch):
    source=Path(__file__).parents[1]/'pykrita/tfm'
    name='_asset_panel_test'
    package=types.ModuleType(name); package.__path__=[str(source)]
    monkeypatch.setitem(sys.modules,name,package)
    manager=types.ModuleType(name+'.manager')
    root=tmp_path/'assets'; root.mkdir()
    manager.assets_directory=lambda:str(root)
    manager.assets_enabled=lambda:True
    monkeypatch.setitem(sys.modules,name+'.manager',manager)
    settings={}
    app=types.SimpleNamespace(readSetting=lambda group,key,default='':settings.get((group,key),default),
                              writeSetting=lambda group,key,value:settings.__setitem__((group,key),value))
    fake=types.ModuleType('krita'); fake.DockWidget=QDockWidget
    fake.InfoObject=fake.Selection=type('Stub',(),{})
    fake.Krita=types.SimpleNamespace(instance=lambda:app)
    monkeypatch.setitem(sys.modules,'krita',fake)
    module=importlib.import_module(name+'.assets.docker')
    yield root,module
    for key in list(sys.modules):
        if key.startswith(name+'.'):
            sys.modules.pop(key,None)


def test_lazy_tree_preserves_unaffected_nodes_and_async_grid(assets):
    root,M=assets
    (root/'A'/'nested').mkdir(parents=True)
    (root/'B').mkdir()
    for i in range(20): save(root/f'{i:03}.png')
    p=M.AssetLibraryDocker(); p.resize(640,480); p.show()
    QApplication.processEvents()
    try:
        a=p._find_folder_item('A'); b=p._find_folder_item('B')
        assert a.childCount()==0 and p._find_folder_item('A/nested') is None
        a.setExpanded(True)
        assert p._find_folder_item('A/nested') is not None
        wait_for(lambda:any(not p.grid.item(i).icon().isNull() for i in range(p.grid.count())))
        (root/'A'/'new').mkdir()
        p._reload('')
        assert p._find_folder_item('B') is b and p._find_folder_item('A') is a
        assert p._find_folder_item('A/new') is not None
        p.tree.setCurrentItem(a)
        assert p.grid.count()==0
        QTest.qWait(60)
        assert p.grid.count()==0  # no stale image deliveries to the new folder
    finally:
        p._thumb_service.close()
        wait_for(lambda:not p._thumb_service.active)
        p.close();p.deleteLater();QApplication.processEvents()


def test_zoom_burst_keeps_visible_asset_and_uniform_sizes(assets):
    from unittest.mock import patch
    _, module = assets
    p = module.AssetLibraryDocker()
    p.resize(760, 480)
    p.show()
    grid = p.grid
    try:
        grid.addItems([str(i) for i in range(1000)])
        for mode in (module.VIEW_THUMB, module.VIEW_LIST):
            grid.set_view_mode(mode)
            grid.scrollToItem(grid.item(500), module.QAbstractItemView.ScrollHint.PositionAtTop)
            QApplication.processEvents()
            anchor = grid.itemAt(module.QPoint(8, 8))
            assert anchor is not None
            previous = grid.iconSize().width()
            setter = 'set_icon_edge' if mode == module.VIEW_THUMB else 'set_list_icon'
            with patch.object(grid, setter, wraps=getattr(grid, setter)) as resize:
                for _ in range(3):
                    grid._queue_zoom(1)
                assert not resize.called
                wait_for(lambda: grid.iconSize().width() != previous)
                assert resize.call_count == 1
            assert grid.iconSize().width() == previous + 3 * (16 if mode == module.VIEW_THUMB else module.LIST_STEP)
            assert grid.visualItemRect(anchor).intersects(grid.viewport().rect())
            assert grid.visualItemRect(anchor).height() == grid._item_size_hint().height()
    finally:
        p._thumb_service.close()
        p.close(); p.deleteLater(); QApplication.processEvents()


def test_reload_rename_and_internal_drop_preserve_state(assets):
    root, M = assets
    (root/'A'/'nested').mkdir(parents=True); (root/'B').mkdir()
    for i in range(80): save(root/'A'/f'{i:03}.png')
    p=M.AssetLibraryDocker();p.resize(420,350);p.show()
    QApplication.processEvents()
    try:
        a=p._find_folder_item('A');a.setExpanded(True)
        p.tree.setCurrentItem(a);QApplication.processEvents()
        p.grid.item(2).setSelected(True);p.grid.item(3).setSelected(True)
        selected=set(p._selected_rels())
        p.grid.verticalScrollBar().setValue(p.grid.verticalScrollBar().maximum()//2)
        scroll=p.grid.verticalScrollBar().value()
        p._reload('A');QApplication.processEvents()
        assert set(p._selected_rels())==selected
        assert p.grid.verticalScrollBar().value()==scroll
        assert p._find_folder_item('A').isExpanded()
        untouched=p._find_folder_item('B')
        a=p._find_folder_item('A');a.setText(0,'Renamed')
        wait_for(lambda:p._browsed=='Renamed')
        assert (root/'Renamed/002.png').is_file()
        assert p._find_folder_item('B') is untouched
        mime=QMimeData();mime.setData('application/x-tfm-assets',json.dumps({'paths':['Renamed/002.png','Renamed/003.png']}).encode())
        p._drop_on_folder('B',mime);QApplication.processEvents()
        assert p._browsed=='B' and p.grid.count()==2
        assert (root/'B/002.png').is_file() and not (root/'Renamed/002.png').exists()
        assert p._selected_rels()==['B/003.png']
    finally:
        p._thumb_service.close();wait_for(lambda:not p._thumb_service.active)
        p.close();p.deleteLater();QApplication.processEvents()


@pytest.mark.parametrize("same", [True, False])
def test_insert_uses_krita_document_equality(assets, same):
    from unittest.mock import Mock
    from types import SimpleNamespace
    _, module = assets
    pending_doc = SimpleNamespace(identity=1)
    panel = Mock()
    panel._pending_insert = dict(generation=1, mode="paint", center=None, doc=pending_doc, view=None)
    panel._document.return_value = SimpleNamespace(identity=1 if same else 2)
    module.AssetLibraryDocker._finish_insert_rels(panel, (1, [("pic", "path", None, None)], None))
    assert panel._insert_one.call_count == int(same)


def test_u16_asset_keeps_16bit_channels_and_alpha(assets):
    import struct
    from qtcompat import QImage, QColor
    pixels = importlib.import_module('_asset_panel_test.assets.pixels')
    image = QImage(1024, 1, QImage.Format.Format_RGBA64)
    for x in range(1024):
        image.setPixelColor(x, 0, QColor.fromRgba64(x * 64, 1234, 5678, 32001))
    raw, width, height = pixels.paint_bytes(image, 'U16')
    assert (width, height) == (1024, 1)
    assert list(struct.iter_unpack('<4H', raw)) == [(5678, 1234, x * 64, 32001) for x in range(1024)]


def test_u16_asset_png_roundtrip_and_profile(assets, tmp_path):
    import struct
    from qtcompat import QRect, QImage
    _, m = assets
    raw = b''.join(struct.pack('<4H', 101, 317, i*64, 0 if not i else 32001) for i in range(1024))
    class Layer:
        def colorModel(self): return 'RGBA'
        def colorDepth(self): return 'U16'
        def colorProfile(self): return 'Test RGB'
        def name(self): return 'Ramp'
        def bounds(self): return QRect(0, 0, 1024, 1)
        def childNodes(self): return []
        def pixelData(self, *args): return raw
        projectionPixelData = pixelData
        def setPixelData(self, data, *args):
            self.restored = bytes(data)
            return True
    src = Layer()
    doc = types.SimpleNamespace(createNode=lambda *args: Layer())
    payload = m.group_asset.capture_paint(src, doc)
    assert payload['color_space']['profile'] == 'Test RGB'
    assert m.group_asset._create_paint_child(doc, 'Ramp', payload).restored == raw
    path = str(tmp_path / 'ramp.png')
    m.write_png(m._projection_image(src, doc, src.bounds()), path)
    assert m.pixels.paint_bytes(QImage(path), 'U16')[0] == raw
    with pytest.raises(m.store.AssetError):
        m.pixels.prepare_layer(src, doc, {'model': 'CMYK', 'depth': 'U16'})
    src.setColorSpace = lambda *args: False
    with pytest.raises(m.store.AssetError):
        m.pixels.prepare_layer(src, doc, dict(model='RGBA', depth='U16', profile='Missing'))

    class FloatLayer(Layer):
        def colorDepth(self): return 'F32'
        def pixelData(self, *args): return struct.pack('<4f', -0.125, 1.5, 0.5, 0.75) * 1024

    src = FloatLayer()
    payload = m.group_asset.capture_paint(src, doc)
    with pytest.raises(m.store.AssetError):
        m.group_asset._create_paint_child(doc, 'HDR', payload)
    doc.createNode = lambda *args: FloatLayer()
    assert m.group_asset._create_paint_child(doc, 'HDR', payload).restored == src.pixelData()
    payload['width'] = 1
    with pytest.raises(m.store.AssetError):
        m.group_asset._create_paint_child(doc, 'HDR', payload)


def test_filter_asset_preserves_binary_lut_and_manual_grain(assets):
    from unittest.mock import Mock
    from qtcompat import QByteArray
    _, m = assets
    filt = Mock()
    filt.name.return_value = 'tfm_guided_color_match'
    blob = QByteArray(b'\x00a\xff\x00')
    m.filter_asset._apply_properties(filt, {'guided_lut': m.filter_asset._jsonable(blob)})
    props = dict(call.args for call in filt.configuration().setProperty.call_args_list)
    assert isinstance(props['guided_lut'], QByteArray) and props['guided_lut'] == blob
    with pytest.raises(m.store.AssetError):
        m.filter_asset._apply_properties(filt, {'guided_lut': {'__base64__': '!!!'}})
    filt.name.return_value = 'tfm_filmgrain'
    m.filter_asset._apply_properties(filt, {'amount': 0, 'seed': 81})
    props = dict(call.args for call in filt.configuration().setProperty.call_args_list)
    assert props['tfm_rgb_version'] == 1 and props['preset'] == 'custom' and props['amount'] == 0


def test_group_mask_capture_and_placement(assets):
    from unittest.mock import Mock
    _, m = assets
    group, mask = Mock(), Mock()
    group.type.return_value = 'grouplayer'
    group.childNodes.return_value = [mask]
    mask.type.return_value = 'transparencymask'
    mask.bounds.return_value = m.QtCore.QRect(7, 9, 2, 1)
    mask.pixelData.return_value = bytes([0, 127])
    payload = m.group_asset.capture(group, None)
    assert 'skipped' not in payload
    assert payload['masks'][0]['pixels'] == 'AH8='
    moved = m.group_asset.translated(payload, 3, -4)
    assert moved['masks'][0]['x'] == 10 and moved['masks'][0]['y'] == 5
    assert payload['masks'][0]['x'] == 7


def test_binary_asset_archive_and_favorites(assets, tmp_path):
    import threading
    from qtcompat import QImage
    root, m = assets
    archive = importlib.import_module('_asset_panel_test.assets.archive')
    image = QImage(2, 1, QImage.Format_ARGB32)
    image.fill(0xffaa55cc)
    path = str(root / 'example.png')
    raw = bytes(range(16))
    coverage = dict(width=2, height=1, x=0, y=0, _binary=b'\x00\xff')
    layer = dict(kind='grouplayer', children=[
        dict(kind='paintlayer', x=3, y=5, width=2, height=1, _binary=raw),
        dict(kind='filterlayer', filter='demo', coverage=coverage)])
    assert archive.save(path, layer, image, threading.Event())
    assert '_binary' not in m.store.read_sidecar(path, index_only=True)['children'][0]
    restored = m.store.read_sidecar(path, strict=True)
    assert restored['children'][0]['_binary'] == raw
    with pytest.raises(m.store.AssetError):
        m.store.read_sidecar(path, strict=True, byte_limit=len(raw))
    assert restored['children'][1]['coverage']['_binary'] == bytes([0, 255])
    m.store.annotate(path, tags='clouds', favorite=True)
    rel = m.store.rename_image(str(root), 'example.png', 'test')
    path = m.store.image_path(str(root), rel)
    assert m.store.annotations(path)['tags'] == 'clouds'
    assert m.store.read_sidecar(path) == restored
    imported = m.store.import_file(str(root), 'dest', path + '.tfmasset')
    assert m.store.read_sidecar(str(root / imported)) == restored
    assert m.store.annotations(str(root / imported)) == {'tags':'clouds','favorite':True}
    assert QImage(str(root / imported)).pixel(0, 0) == 0xffaa55cc
    cancelled = threading.Event()
    cancelled.set()
    assert not archive.save(str(root / 'cancel.png'), restored, image, cancelled)
    assert not list(root.glob('cancel*'))
    m.store.delete_image(str(root), rel)
    assert not list(root.glob('test*'))


def test_asset_filter_deselects_hidden_items(assets):
    root, m = assets
    save(root/'first.png')
    save(root/'second.png')
    m.store.annotate(str(root/'second.png'), tags='Clouds', favorite=True)
    panel = m.AssetLibraryDocker()
    try:
        panel.grid.item(0).setSelected(True)
        panel.asset_query.setText('clouds')
        assert panel.grid.item(0).isHidden() and not panel.grid.item(1).isHidden()
        assert 'first.png' not in panel._selected_rels()
        panel.asset_query.clear()
        panel.only_favorites.setChecked(True)
        assert panel.grid.item(0).isHidden() and not panel.grid.item(1).isHidden()
    finally:
        panel._thumb_service.close()
        wait_for(lambda:not panel._thumb_service.active)
        panel.close()
        panel.deleteLater()
        QApplication.processEvents()
