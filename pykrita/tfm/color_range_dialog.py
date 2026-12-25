"""Advanced Selection dialog UI."""
from krita import Krita, Selection
from .menus.qtcompat import (
    Qt, QByteArray, QObject, QRunnable, QThreadPool, QTimer, pyqtSignal,
    QApplication, QCheckBox, QComboBox, QDialog, QDialogButtonBox, QFrame,
    QHBoxLayout, QLabel, QMessageBox, QPushButton, QSlider, QSpinBox, QVBoxLayout,
    QImage, QPixmap, QColor, QtWidgets,
)
from .i18n import tr
from .color_range_native import channel_mask as native_channel_mask
from .color_range_native import combine as native_combine, refine
from .color_range_native import mask as native_mask
from .color_range_native import perceptual as native_perceptual
from .color_range_overlay import ColorRangeOverlay
from .color_range import (
    TOOL_TITLE, _MODE_GROUPS, _enum, _image_format, _luminance_bytes,
    _CaptureSignals, _LuminanceJob, _open_dialogs,
)

def _calculate_mask(source, luminance, key):
    base, samples, grow, feather, contrast = key
    raw = _base_mask(source, luminance, base, samples)
    return refine(raw, source.width(), source.height(), grow, feather, contrast)


def _base_mask(source, luminance, key, samples):
    mode, threshold, enabled, tolerance, softness, inverted, rgba = key
    options = dict(threshold_enabled=enabled, tolerance=tolerance, softness=softness)
    if mode == 'color':
        target = QColor.fromRgba(rgba)
        samples = samples or [(target.red(), target.green(), target.blue(), .5, .5, True)]
        return native_mask(source, samples, max(1, round(threshold * 200 / 255)),
                           False, 1.0, inverted, **options)
    if mode.startswith('hue_') or mode in ('skin', 'highlights', 'midtones', 'shadows'):
        return native_perceptual(source, luminance, mode, threshold, inverted, **options)
    if mode in ('red', 'green', 'blue', 'luminance'):
        return native_channel_mask(source, luminance, mode, threshold, inverted, **options)
    raise ValueError(tr('Unknown color range selection mode.', '未知的高级选区模式。'))


class _PreviewJob(QRunnable):
    def __init__(self, generation, source, luminance, key, signals):
        super().__init__()
        self.generation = generation
        self.source = source
        self.luminance = luminance
        self.key = key
        self.signals = signals

    def run(self):
        try:
            mask = _calculate_mask(self.source, self.luminance, self.key)
            error = None
        except Exception as caught:
            mask, error = None, caught
        self.signals.finished.emit((self.generation, self.key, mask, error))


class ColorRangeDialog(QDialog):
    def __init__(self, document, parent=None):
        super().__init__(parent)
        self.document = document
        self.setWindowTitle(TOOL_TITLE())
        self._source_generation = 0
        self._preview_busy = False
        self._finished = False
        self._preview_signals = _CaptureSignals()
        self._preview_signals.finished.connect(self._preview_ready)
        self.finished.connect(self._end_preview)
        self._capture_signals = _CaptureSignals()
        self._capture_signals.finished.connect(self._on_capture_ready)
        self.source = self._read_projection()
        self.luminance = None
        self._bind_document_changes()
        self.target_color = QColor(255, 255, 255)
        self.mask_mode = QComboBox()
        for group in _MODE_GROUPS:
            if self.mask_mode.count():
                self.mask_mode.insertSeparator(self.mask_mode.count())
            for (english, chinese), key in group:
                self.mask_mode.addItem(tr(english, chinese), key)
        self._mask_cache_key = None
        self._mask_cache = None
        self.color_button = QPushButton(tr('Choose Color…', '选择颜色…'))
        self.color_button.clicked.connect(self.choose_color)
        self.color_button.setVisible(False)
        self.samples = []
        self.picker = QPushButton(tr('Sample canvas', '画布取样'))
        self.picker.setCheckable(True)
        self.picker.setToolTip(tr('Click to replace, Shift adds, Alt excludes. Esc exits sampling.',
                                  '单击替换，Shift 添加，Alt 排除，Esc 退出取样。'))
        self.picker.toggled.connect(self._sampling)
        self.grow = QSpinBox()
        self.grow.setRange(-64, 64)
        self.feather = QSpinBox()
        self.feather.setRange(0, 64)
        self.contrast = QSpinBox()
        self.contrast.setRange(0, 100)
        self.contrast.setSuffix('%')
        self.combination = QComboBox()
        for label, mode in [(tr('Replace', '替换'), 'replace'), (tr('Add', '添加'), 'add'),
                            (tr('Subtract', '减去'), 'subtract'), (tr('Intersect', '交集'), 'intersect')]:
            self.combination.addItem(label, mode)
        self.preview = QLabel()
        self.preview.setFixedSize(300, 220)
        self.preview.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.preview.setMinimumHeight(220)
        # Keep the historical threshold behavior as the default. The new
        # overrides remain off until explicitly enabled.
        self.threshold_enabled = QCheckBox(tr('Threshold', '阈值'))
        self.threshold_enabled.setChecked(True)
        self.threshold = QSpinBox(); self.threshold.setRange(0, 255); self.threshold.setValue(128)
        self.slider = QSlider(_enum(Qt, 'Horizontal')); self.slider.setRange(0, 255); self.slider.setValue(128)
        self.slider.valueChanged.connect(self.threshold.setValue)
        self.threshold.valueChanged.connect(self.slider.setValue)
        self.threshold_enabled.toggled.connect(self._set_threshold_controls)
        self.tolerance_enabled = QCheckBox(tr('Color Tolerance', '颜色容差'))
        self.tolerance_enabled.setToolTip(tr(
            'Override the color-match distance independently of Threshold.',
            '独立于阈值，单独覆盖颜色匹配距离。',
        ))
        self.tolerance_enabled.setChecked(False)
        self.tolerance = QSpinBox(); self.tolerance.setRange(0, 255); self.tolerance.setValue(32)
        self.tolerance_slider = QSlider(_enum(Qt, 'Horizontal')); self.tolerance_slider.setRange(0, 255); self.tolerance_slider.setValue(32)
        self.tolerance_slider.valueChanged.connect(self.tolerance.setValue)
        self.tolerance.valueChanged.connect(self.tolerance_slider.setValue)
        self.tolerance_slider.setEnabled(False)
        self.tolerance.setEnabled(False)
        self.tolerance_enabled.toggled.connect(self.tolerance_slider.setEnabled)
        self.tolerance_enabled.toggled.connect(self.tolerance.setEnabled)
        self.softness_enabled = QCheckBox(tr('Softness', '柔和度'))
        self.softness_enabled.setToolTip(tr(
            'Override edge feathering independently of Threshold and Color Tolerance.',
            '独立于阈值和颜色容差，单独覆盖边缘羽化。',
        ))
        self.softness_enabled.setChecked(False)
        self.softness = QSpinBox(); self.softness.setRange(0, 255); self.softness.setValue(12)
        self.softness_slider = QSlider(_enum(Qt, 'Horizontal')); self.softness_slider.setRange(0, 255); self.softness_slider.setValue(12)
        self.softness_slider.valueChanged.connect(self.softness.setValue)
        self.softness.valueChanged.connect(self.softness_slider.setValue)
        self.softness_slider.setEnabled(False)
        self.softness.setEnabled(False)
        self.softness_enabled.toggled.connect(self.softness_slider.setEnabled)
        self.softness_enabled.toggled.connect(self.softness.setEnabled)
        self.invert = QCheckBox(tr('Invert', '反相'))
        defaults = Krita.instance()
        saved_mode = defaults.readSetting('TFM', 'color_range_default_mode', 'luminance')
        self.mask_mode.setCurrentIndex(max(0, self.mask_mode.findData(saved_mode)))
        try:
            saved_threshold = max(0, min(255, int(defaults.readSetting('TFM', 'color_range_default_threshold', '128'))))
        except (TypeError, ValueError):
            saved_threshold = 128
        self.threshold.setValue(saved_threshold)
        self.invert.setChecked(defaults.readSetting('TFM', 'color_range_default_invert', 'false').lower() == 'true')
        from .ui_chrome import apply_warning_label
        layout = QVBoxLayout(self)
        layout.setContentsMargins(16, 16, 16, 16)
        layout.setSpacing(10)
        layout.addWidget(self.mask_mode)
        colors = QHBoxLayout()
        colors.addWidget(self.color_button)
        colors.addWidget(self.picker)
        layout.addLayout(colors)
        row = QHBoxLayout()
        for label, box in [(tr('Grow / shrink', '扩展 / 收缩'), self.grow),
                           (tr('Feather', '羽化'), self.feather), (tr('Contrast', '对比度'), self.contrast)]:
            row.addWidget(QLabel(label))
            row.addWidget(box)
            box.valueChanged.connect(self.schedule_refresh)
        layout.addLayout(row)
        row = QHBoxLayout()
        row.addWidget(QLabel(tr('Preview operation', '预览运算')))
        row.addWidget(self.combination)
        self.combination.currentIndexChanged.connect(self.schedule_refresh)
        self.target_info = QLabel()
        row.addWidget(self.target_info, 1)
        layout.addLayout(row)
        row = QHBoxLayout(); row.addWidget(self.threshold_enabled); row.addWidget(self.slider, 1); row.addWidget(self.threshold); layout.addLayout(row)
        row = QHBoxLayout(); row.addWidget(self.tolerance_enabled); row.addWidget(self.tolerance_slider, 1); row.addWidget(self.tolerance); layout.addLayout(row)
        row = QHBoxLayout(); row.addWidget(self.softness_enabled); row.addWidget(self.softness_slider, 1); row.addWidget(self.softness); layout.addLayout(row)
        preview_frame = QFrame()
        preview_frame.setFrameShape(_enum(QFrame, 'StyledPanel') or getattr(QFrame.Shape, 'StyledPanel', QFrame.StyledPanel))
        preview_frame.setFrameShadow(_enum(QFrame, 'Sunken') or getattr(QFrame.Shadow, 'Sunken', QFrame.Sunken))
        preview_inner = QHBoxLayout(preview_frame)
        preview_inner.setContentsMargins(8, 8, 8, 8)
        preview_inner.addStretch()
        preview_inner.addWidget(self.preview)
        preview_inner.addStretch()
        layout.addWidget(preview_frame, 1)
        layout.addWidget(self.invert)
        self.preview.setToolTip(tr('White: selected. Black: unselected.', '白色：已选。黑色：未选。'))
        buttons = QHBoxLayout()
        self.select_button = QPushButton(tr('Add', '添加'))
        self.deselect_button = QPushButton(tr('Subtract', '减去'))
        self.clean_button = QPushButton(tr('Clear', '清除'))
        self.reselect_button = QPushButton(tr('Replace', '替换'))
        self.refresh_source_button = QPushButton(tr('Refresh Source', '刷新来源'))
        self.refresh_source_button.setToolTip(tr(
            'Reread the canvas after it changes, so the selection is not based on a stale image.',
            '画布变化后重新读取，避免基于过期图像做选区。',
        ))
        self.source_status = QLabel('')
        apply_warning_label(self.source_status)
        self.clean_button.clicked.connect(self.clean_selection)
        self.reselect_button.clicked.connect(lambda: self.apply_mode('replace', close=False))
        self.select_button.clicked.connect(lambda: self.apply_mode('add', close=False))
        self.deselect_button.clicked.connect(lambda: self.apply_mode('subtract', close=False))
        self.refresh_source_button.clicked.connect(self.refresh_source_from_canvas)
        buttons.addWidget(self.reselect_button)
        buttons.addWidget(self.select_button)
        buttons.addWidget(self.deselect_button)
        buttons.addWidget(self.clean_button)
        layout.addLayout(buttons)
        output_row = QHBoxLayout()
        output_row.addWidget(self.refresh_source_button)
        self.mask_button = QPushButton(tr('Create Transparency Mask', '生成透明度蒙版'))
        self.mask_button.setToolTip(tr('Use the preview on the active layer and keep the selection.',
                                       '将预览结果用作当前图层的透明度蒙版，保留已有选区。'))
        self.mask_button.clicked.connect(lambda: self.apply_mode(self.combination.currentData(), close=True, as_mask=True))
        output_row.addWidget(self.mask_button)
        layout.addLayout(output_row)
        layout.addWidget(self.source_status)
        box = QDialogButtonBox(_enum(QDialogButtonBox, 'Ok') | _enum(QDialogButtonBox, 'Cancel'))
        ok_button = box.button(_enum(QDialogButtonBox, 'Ok'))
        if ok_button is not None:
            ok_button.setText(tr('Apply preview and close', '应用预览并关闭'))
        box.accepted.connect(self.apply); box.rejected.connect(self.reject); layout.addWidget(box)
        self.timer = QTimer(self); self.timer.setSingleShot(True); self.timer.timeout.connect(self.refresh)
        self._preview_image = QImage()
        for signal in (self.threshold.valueChanged, self.threshold_enabled.toggled,
                       self.tolerance.valueChanged, self.tolerance_enabled.toggled,
                       self.softness.valueChanged, self.softness_enabled.toggled,
                       self.invert.toggled):
            signal.connect(self.schedule_refresh)
        self.mask_mode.currentIndexChanged.connect(self.change_mode)
        self.preview_mode = QComboBox()
        self.preview_mode.addItem(tr('Selection Outline', '选区轮廓'), 'selection')
        self.preview_mode.addItem(tr('Black & White', '黑白预览'), 'black_white')
        self.preview_mode.addItem(tr('Quick Mask', '快速蒙版'), 'quick_mask')
        self.overlay = None
        self.preview_mode.currentIndexChanged.connect(self.update_canvas_preview)
        self.finished.connect(self._remove_canvas_preview)
        destroyed = getattr(self.document, 'destroyed', None)
        if destroyed is not None:
            destroyed.connect(self._remove_canvas_preview)
        layout.insertWidget(1, self.preview_mode)
        large = self.source.width() * self.source.height() >= 1024 * 1024
        self._capture_source(self.source, async_=large)
        self.change_mode()
        self.refresh()

    def _bind_document_changes(self):
        self._source_stale = False
        modified = getattr(self.document, 'imageModified', None) or getattr(self.document, 'modified', None)
        if modified is not None and hasattr(modified, 'connect'):
            try:
                modified.connect(self._mark_source_stale)
            except Exception:
                pass
        sig = getattr(self.document, 'sigProgress', None)
        # Prefer periodic check while open: document may not expose a clean modified signal on all builds.
        self._stale_timer = QTimer(self)
        self._stale_timer.setInterval(1000)
        self._stale_timer.timeout.connect(self._check_source_freshness)
        self._stale_timer.start()
        self.finished.connect(self._stale_timer.stop)

    def _mark_source_stale(self, *_):
        self._source_stale = True
        self.source_status.setText(tr(
            'Canvas changed. Click Refresh Source before applying.',
            '画布已变化。应用前请先点「刷新来源」。',
        ))

    def _check_source_freshness(self):
        if Krita.instance().activeDocument() != self.document:
            self.source_status.setText(tr(
                'Active document changed. Close this window or switch back.',
                '当前文档已切换。请关闭此窗口或切回原文档。',
            ))
            return
        # Heuristic: if projection size changed, source is stale.
        try:
            if self.source is not None and (
                self.source.width() != self.document.width()
                or self.source.height() != self.document.height()
            ):
                self._mark_source_stale()
        except Exception:
            pass

    def _apply_captured(self, source, luminance):
        self._source_generation += 1
        self.source = source
        self.luminance = luminance
        self._mask_cache_key = None
        self._mask_cache = None
        self._source_stale = False
        if hasattr(self, 'source_status'):
            self.source_status.setText('')

    def _read_projection(self):
        source = self.document.projection(0, 0, self.document.width(), self.document.height()).convertToFormat(
            _image_format('Format_ARGB32'))
        if source.isNull():
            raise ValueError(tr('Unable to read the image projection.', '无法读取图像投影。'))
        return source

    def _capture_source(self, source=None, async_=False):
        if source is None:
            source = self._read_projection()
        elif source.isNull():
            raise ValueError(tr('Unable to read the image projection.', '无法读取图像投影。'))
        if not async_:
            self._apply_captured(source, _luminance_bytes(source))
            return
        # Projection stays on the UI thread; luminance packing moves off it.
        self._source_generation += 1
        generation = self._source_generation
        if hasattr(self, 'source_status'):
            self.source_status.setText(tr('Refreshing source…', '正在刷新来源…'))
        QThreadPool.globalInstance().start(_LuminanceJob(generation, QImage(source), self._capture_signals))

    def _on_capture_ready(self, result):
        generation, source, luminance, error = result
        if self._finished or generation != self._source_generation:
            return
        if error is not None:
            if hasattr(self, 'source_status'):
                self.source_status.setText('')
            QMessageBox.warning(self, TOOL_TITLE(), str(error))
            return
        self._apply_captured(source, luminance)
        self.schedule_refresh()

    def _refresh_source(self, async_=False):
        self._capture_source(self._read_projection(), async_=async_)
        return True

    def refresh_source_from_canvas(self):
        """Re-read document projection while the non-modal dialog stays open."""
        if Krita.instance().activeDocument() != self.document:
            QMessageBox.warning(self, TOOL_TITLE(), tr(
                'The active document has changed.',
                '当前文档已切换。',
            ))
            return
        try:
            self._refresh_source(async_=True)
        except (RuntimeError, ValueError) as error:
            QMessageBox.warning(self, TOOL_TITLE(), str(error))

    def _set_threshold_controls(self, enabled):
        self.slider.setEnabled(enabled)
        self.threshold.setEnabled(enabled)
        self.schedule_refresh()

    def change_mode(self, *args):
        color_mode = self.mask_mode.currentData() == 'color'
        self.color_button.setVisible(color_mode)
        self.picker.setVisible(color_mode)
        if not color_mode:
            self.picker.setChecked(False)
        self.threshold_enabled.setText(tr('Threshold', '阈值'))
        self.schedule_refresh()

    def _sampling(self, enabled):
        if enabled and self.overlay is None:
            self.update_canvas_preview()
        if self.overlay is None:
            self.picker.setChecked(False)
            return
        self.overlay.sample_callback = self._sample_canvas if enabled else None
        self.overlay.setAttribute(Qt.WidgetAttribute.WA_TransparentForMouseEvents, not enabled)
        if enabled:
            self.overlay.setCursor(_enum(Qt, 'CrossCursor'))
        else:
            self.overlay.unsetCursor()

    def _sample_canvas(self, x, y, modifiers):
        if not self.source.rect().contains(x, y):
            return
        color = self.source.pixelColor(x, y)
        remove = bool(modifiers & Qt.KeyboardModifier.AltModifier)
        add = bool(modifiers & Qt.KeyboardModifier.ShiftModifier)
        if not (remove or add):
            self.samples.clear()
        if not self.samples and (remove or add):
            c = self.target_color
            self.samples.append((c.red(), c.green(), c.blue(), .5, .5, True))
        if len(self.samples) >= 32:
            self.source_status.setText(tr('Up to 32 samples.', '最多支持 32 个采样点。'))
            return
        self.samples.append((color.red(), color.green(), color.blue(),
                             (x + .5) / self.source.width(), (y + .5) / self.source.height(), not remove))
        if not remove:
            self.target_color = color
        self.color_button.setText('{}  ({})'.format(self.target_color.name(), len(self.samples)))
        self.schedule_refresh()

    def keyPressEvent(self, event):
        if self.picker.isChecked() and event.key() == Qt.Key.Key_Escape:
            self.picker.setChecked(False)
            return
        super().keyPressEvent(event)

    def choose_color(self):
        color = QtWidgets.QColorDialog.getColor(
            self.target_color, self, tr('Mask Color', '蒙版颜色'))
        if color.isValid():
            self.samples.clear()
            self.target_color = color
            self.color_button.setText(tr('Color: ', '颜色：') + color.name())
            self.schedule_refresh()

    def schedule_refresh(self, *args):
        self.timer.start(65)

    def _canvas_for_view(self, window, view):
        if view is None:
            raise RuntimeError(tr('Unable to identify the active canvas.', '无法识别当前画布。'))
        names = ('KisOpenGLCanvas2', 'KisQPainterCanvas')

        def collect(root):
            if root is None:
                return []
            found = []
            try:
                widgets = root.findChildren(QtWidgets.QWidget)
            except (RuntimeError, AttributeError):
                return []
            for widget in widgets:
                try:
                    if widget.isVisible() and widget.metaObject().className() in names:
                        found.append(widget)
                except RuntimeError:
                    continue
            return found

        try:
            host = window.qwindow()
        except (RuntimeError, AttributeError):
            host = None
        if host is not None:
            try:
                areas = host.findChildren(QtWidgets.QMdiArea)
            except (RuntimeError, AttributeError):
                areas = []
            for area in areas:
                sub = area.activeSubWindow()
                found = collect(sub)
                if found:
                    return found[0]
            found = collect(host)
            if found:
                return found[0]
        raise RuntimeError(tr('Unable to identify the active canvas.', '无法识别当前画布。'))

    def update_canvas_preview(self, *args):
        self._remove_canvas_preview()
        mode = self.preview_mode.currentData()
        try:
            if self.source is None or self.source.isNull():
                self._refresh_source()
            window = Krita.instance().activeWindow()
            view = window.activeView() if window else None
            if view is None or view.document() != self.document:
                raise RuntimeError(tr('The original document is not active.', '原文档未处于活动状态。'))
            canvas = self._canvas_for_view(window, view)
            self.overlay = ColorRangeOverlay(canvas, view, self.document,
                                              lambda: window.activeView() == view)
            self.refresh()
            self.overlay.show()
            self.overlay.raise_()
            if self.picker.isChecked():
                self._sampling(True)
        except (RuntimeError, ValueError, AttributeError) as error:
            self._remove_canvas_preview()
            self.preview_mode.blockSignals(True)
            self.preview_mode.setCurrentIndex(0)
            self.preview_mode.blockSignals(False)
            QMessageBox.warning(self, TOOL_TITLE(), str(error))

    def _remove_canvas_preview(self, *args):
        overlay, self.overlay = self.overlay, None
        if overlay is not None:
            try:
                overlay.close()
                overlay.deleteLater()
            except RuntimeError:
                pass

    def showEvent(self, event):
        super().showEvent(event)
        if self.overlay is None and Krita.instance().activeWindow() is not None:
            self.update_canvas_preview()

    def closeEvent(self, event):
        self.timer.stop()
        self._source_generation += 1
        self._remove_canvas_preview()
        super().closeEvent(event)

    def _mask_key(self):
        base = (self.mask_mode.currentData(), self.threshold.value(), self.threshold_enabled.isChecked(),
                self.tolerance.value() if self.tolerance_enabled.isChecked() else None,
                self.softness.value() if self.softness_enabled.isChecked() else None,
                self.invert.isChecked(), self.target_color.rgba())
        return base, tuple(self.samples), self.grow.value(), self.feather.value(), self.contrast.value()

    def mask(self):
        key = self._mask_key()
        if key != self._mask_cache_key:
            self._mask_cache = _calculate_mask(self.source, self.luminance, key)
            self._mask_cache_key = key
        return self._mask_cache

    def _end_preview(self, *_):
        self._finished = True
        self.timer.stop()

    def _preview_ready(self, result):
        self._preview_busy = False
        if self._finished:
            return
        generation, key, mask, error = result
        if generation != self._source_generation or key != self._mask_key():
            if not self.timer.isActive():
                self.refresh()
            return
        if error is not None:
            self.preview.clear()
            self._preview_image = QImage()
            self.preview.setText(str(error))
            return
        self._mask_cache_key, self._mask_cache = key, mask
        self.refresh()

    def _show_preview(self, mask):
        width, height = self.source.width(), self.source.height()
        image = QImage(bytes(mask), width, height, width, _image_format('Format_Indexed8')).copy()
        image.setColorTable([0xff000000 | v << 16 | v << 8 | v for v in range(256)])
        box = self.preview.size()
        if width > box.width() or height > box.height():
            image = image.scaled(
                box,
                _enum(Qt, 'KeepAspectRatio'),
                _enum(Qt, 'FastTransformation'),
            )
        self._preview_image = image
        self.preview.setPixmap(QPixmap.fromImage(image))

    def preview_image(self):
        return self._preview_image

    def refresh(self):
        if self._finished or self.luminance is None:
            return
        key = self._mask_key()
        if self.source.width() * self.source.height() >= 1024 * 1024 and key != self._mask_cache_key:
            if not self._preview_busy:
                self._preview_busy = True
                QThreadPool.globalInstance().start(_PreviewJob(
                    self._source_generation, self.source, self.luminance, key, self._preview_signals))
            return
        try:
            mask = self.combined_mask(self.combination.currentData())
            self.target_info.setText(tr("Projection · {} × {}", "合成图 · {} × {}").format(
                self.source.width(), self.source.height()))
            current = getattr(self.document, "activeNode", lambda: None)()
            name = getattr(current, "name", lambda: "")()
            self.mask_button.setToolTip(tr("Mask target: ", "蒙版目标：") + name)
            self._show_preview(mask)
            if self.overlay is not None:
                self.overlay.set_mask(mask, self.source.width(), self.source.height(), self.preview_mode.currentData())
        except (RuntimeError, ValueError, TypeError) as error:
            self.timer.stop()
            self.preview.clear()
            self._preview_image = QImage()
            self.preview.setText(str(error))


    def combined_mask(self, mode=None):
        result = self.mask()
        mode = mode or 'replace'
        if mode == 'replace':
            return result
        existing = self.document.selection()
        if existing is None:
            old = bytes([255 if mode in ('subtract', 'intersect') else 0]) * len(result)
        else:
            old = bytes(existing.pixelData(0, 0, self.source.width(), self.source.height()))
            if len(old) != len(result):
                raise ValueError(tr('Unable to read the current selection.', '无法读取当前选区。'))
        return native_combine(result, old, mode)

    def clean_selection(self):
        if Krita.instance().activeDocument() != self.document:
            QMessageBox.warning(self, TOOL_TITLE(), tr(
                'The active document has changed.',
                '当前文档已切换。',
            ))
            return
        try:
            if self.document.selection() is not None:
                self.document.setSelection(None)
                self.document.waitForDone()
                self.document.refreshProjection()
        except Exception as error:
            QMessageBox.warning(self, TOOL_TITLE(), str(error))
            return
        self.schedule_refresh()

    def apply(self):
        self.apply_mode(self.combination.currentData(), close=True)

    def apply_mode(self, mode, close=False, as_mask=False):
        if Krita.instance().activeDocument() != self.document:
            QMessageBox.warning(self, TOOL_TITLE(), tr(
                'The active document has changed.',
                '当前文档已切换。',
            ))
            return
        QApplication.setOverrideCursor(_enum(Qt, 'WaitCursor'))
        holder = None
        try:
            # Some hosts omit edit notifications. Compare actual projection pixels
            # before reusing any preview, including after same-size canvas edits.
            current = self._read_projection()
            if self.luminance is None or current != self.source:
                self._capture_source(current)
            else:
                self._source_generation += 1  # Discard older in-flight captures.
                self._source_stale = False
                self.source_status.clear()
            width, height = self.source.width(), self.source.height()
            combined = self.combined_mask(mode)
            selection = Selection()
            # Binding the detached mask supplies finite image bounds. Invert
            # twice then invalidates Krita 5.3's stale outline cache without
            # changing any coverage bytes or adding document undo commands.
            selection.setPixelData(QByteArray(combined), 0, 0, width, height)
            holder = self.document.createSelectionMask('Color Range cache')
            holder.setSelection(selection)
            selection.invert()
            selection.invert()
            # Krita assigns a new parent to the global selection. Keep the
            # temporary selection mask as the sole owner of its pixel device.
            if as_mask:
                layer = self.document.activeNode()
                if (not layer or not layer.type().endswith('layer') or layer.locked()
                        or layer == self.document.rootNode()):
                    raise ValueError(tr('Choose an unlocked layer.', '请选择未锁定的图层。'))
                mask = self.document.createTransparencyMask(TOOL_TITLE())
                if not mask:
                    raise ValueError(tr('Could not create the mask.', '无法创建蒙版。'))
                mask.setSelection(selection.duplicate())
                if not layer.addChildNode(mask, None):
                    raise ValueError(tr('Could not attach the mask.', '无法添加蒙版。'))
                self.document.waitForDone()
            else:
                self.document.setSelection(selection.duplicate())
                self.document.waitForDone()
                show_selection = Krita.instance().action('toggle_display_selection')
                if show_selection is not None and not show_selection.isChecked():
                    show_selection.trigger()
            self.document.refreshProjection()
        except Exception as error:
            QMessageBox.warning(self, TOOL_TITLE(), str(error))
            return
        finally:
            if holder is not None:
                try:
                    remove = getattr(holder, 'remove', None)
                    if remove is not None:
                        remove()
                        self.document.waitForDone()
                except (RuntimeError, AttributeError):
                    pass
            QApplication.restoreOverrideCursor()
        if close:
            self.accept()
        else:
            self.schedule_refresh()
