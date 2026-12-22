"""Qt front end. The GUI thread never owns a Bluetooth object."""

import asyncio
import os
import sys
import threading
from pathlib import Path

from PySide6.QtCore import QLocale, QPoint, Qt, QThread, Signal
from PySide6.QtGui import (
    QColor,
    QFontDatabase,
    QIcon,
    QPainter,
    QPen,
    QPixmap,
    QTextLayout,
)
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QComboBox,
    QFileDialog,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QProgressBar,
    QPushButton,
    QSpinBox,
    QVBoxLayout,
    QWidget,
)

from .engine import Session
from .image import Image
from .transport import check_backend, connect, discover

STYLE = """
QWidget {background:#f3f6fa; color:#18253d; font-size:14px;}
QLabel, QCheckBox {background:transparent;}
QLabel#brand {font-size:24px; font-weight:750; color:#152949;}
QLabel#muted {font-size:13px; color:#546682;}
QFrame#card {background:white; border:1px solid #dfe6ee; border-radius:16px;}
QFrame#monitor {background:#132947; border-radius:16px;}
QFrame#monitor QLabel {color:#c2d4ea; font-size:13px;}
QFrame#monitor QLabel#phase {font-size:17px; color:white; font-weight:600;}
QFrame#monitor QLabel#percent {font-size:23px; color:#68e0c9; font-weight:700;}
QFrame#monitor QLabel#hash {font-size:18px; color:white; font-weight:600;}
QPushButton,QComboBox,QLineEdit,QSpinBox {
    background:white; border:1px solid #cad5e3; border-radius:8px;
    min-height:36px; padding:0 10px; }
QPushButton {color:#2057b0; font-weight:600;}
QPushButton:hover {background:#edf4ff;}
QPushButton#go {background:#205bca; border:0; color:white; min-height:44px; padding:0 28px;}
QPushButton#go:hover {background:#194ba8;}
QPushButton:disabled,QLineEdit:disabled,QComboBox:disabled,QSpinBox:disabled {
    color:#61748c; background:#f1f4f8; }
QProgressBar {border:none; border-radius:4px; background:#344e70; min-height:8px; max-height:8px;}
QProgressBar::chunk {background:#5de1be; border-radius:4px;}
QCheckBox {spacing:8px;}
QCheckBox::indicator {width:16px; height:16px; border:1px solid #9bafc9; border-radius:5px; background:white;}
QCheckBox::indicator:checked {background:#205bca; border:3px solid #b5d2ff; width:12px; height:12px;}
QComboBox::drop-down {border:none; width:26px;}
QSpinBox::up-button,QSpinBox::down-button {border:none; width:22px;}
"""


class Choice(QComboBox):
    def paintEvent(self, event):
        super().paintEvent(event)
        painter = QPainter(self)
        painter.setRenderHint(QPainter.Antialiasing)
        painter.setPen(QPen(QColor("#526c8e"), 1.7, Qt.SolidLine, Qt.RoundCap))
        x, y = self.width() - 15, self.height() // 2
        painter.drawPolyline([QPoint(x - 4, y - 2), QPoint(x, y + 2), QPoint(x + 4, y - 2)])
        painter.end()


def mark():
    pix = QPixmap(88, 88)
    pix.fill(Qt.transparent)
    p = QPainter(pix)
    p.setRenderHint(QPainter.Antialiasing)
    p.setPen(Qt.NoPen)
    p.setBrush(QColor("#205bca"))
    p.drawRoundedRect(0, 0, 88, 88, 24, 24)
    for i, height in enumerate((16, 34, 52, 28)):
        p.setPen(QPen(QColor("#8ef6da" if i == 2 else "white"), 8, Qt.SolidLine, Qt.RoundCap))
        p.drawLine(23 + i * 14, 44 - height // 2, 23 + i * 14, 44 + height // 2)
    p.end()
    pix.setDevicePixelRatio(2)
    return pix


class Job(QThread):
    event = Signal(str, dict)

    def __init__(self, simulate, options):
        super().__init__()
        self.simulate, self.options = simulate, options
        self.stop = threading.Event()

    def send(self, name, **data):
        self.event.emit(name, data)

    async def execute(self):
        if self.options is None:
            self.send("devices", items=await discover(self.simulate))
            return
        device, path, delta, xz, mode, window, reboot = self.options
        if self.simulate and not path:
            from .sim import example

            data = example()
        else:
            data = Path(path).read_bytes()
        image = Image.parse(data)
        if self.stop.is_set():
            raise asyncio.CancelledError
        async with connect(device, self.simulate) as port:
            await Session(port, self.send, self.stop.is_set).run(
                image, mode, [delta] if delta else [], window, reboot, [xz] if xz else []
            )

    def run(self):
        try:
            asyncio.run(self.execute())
        except asyncio.CancelledError:
            self.send("cancelled")
        except Exception as exc:  # noqa: BLE001 - report backend errors at the GUI boundary
            self.send("error", message=f"{type(exc).__name__} · {exc or 'Timeout'}")


class Window(QWidget):
    def __init__(self, simulate=False, english=False):
        super().__init__()
        self.simulate, self.en = simulate, english
        self.job = None
        self.result = None
        self.setWindowTitle("FastOTA · ESP32-C3" + (" · SIM" if simulate else ""))
        self.resize(780, 680)
        self.setMinimumWidth(690)
        root = QVBoxLayout(self)
        root.setContentsMargins(28, 24, 28, 24)
        root.setSpacing(18)
        header = QHBoxLayout()
        logo = QLabel()
        logo.setPixmap(mark())
        self.setWindowIcon(QIcon(logo.pixmap()))
        header.addWidget(logo)
        header.addSpacing(6)
        header.addWidget(QLabel("FastOTA", objectName="brand"))
        header.addStretch()
        self.platform = QLabel(objectName="muted")
        header.addWidget(self.platform)
        header.addSpacing(8)
        self.language = QPushButton()
        self.language.clicked.connect(self.translate)
        header.addWidget(self.language)
        root.addLayout(header)

        card = QFrame(objectName="card")
        form = QGridLayout(card)
        form.setContentsMargins(22, 20, 22, 20)
        form.setHorizontalSpacing(14)
        form.setVerticalSpacing(14)
        form.setColumnStretch(1, 1)
        self.labels = [QLabel() for _ in range(5)]
        for row, label in enumerate(self.labels):
            form.addWidget(label, row, 0)
        self.device = Choice()
        self.device.setMinimumContentsLength(15)
        self.device.setSizeAdjustPolicy(QComboBox.AdjustToMinimumContentsLengthWithIcon)
        self.scan = QPushButton()
        self.scan.clicked.connect(lambda: self.launch(None))
        form.addWidget(self.device, 0, 1)
        form.addWidget(self.scan, 0, 2)
        self.bin, self.delta, self.xz = QLineEdit(), QLineEdit(), QLineEdit()
        self.browse = []
        for row, field in enumerate((self.bin, self.delta, self.xz), 1):
            field.setClearButtonEnabled(True)
            field.textChanged.connect(self.enable)
            button = QPushButton()
            button.clicked.connect(lambda _, f=field: self.pick(f))
            self.browse.append(button)
            form.addWidget(field, row, 1)
            form.addWidget(button, row, 2)
        controls = QHBoxLayout()
        self.mode = Choice()
        self.window = QSpinBox()
        self.window.setButtonSymbols(QSpinBox.NoButtons)
        self.window.setRange(1, 64)
        self.window.setValue(64)
        self.window_label = QLabel()
        self.reboot = QCheckBox()
        controls.addWidget(self.mode, 2)
        controls.addSpacing(8)
        controls.addWidget(self.window_label)
        controls.addWidget(self.window, 1)
        controls.addStretch()
        controls.addWidget(self.reboot)
        form.addLayout(controls, 4, 1, 1, 2)
        root.addWidget(card)

        panel = QFrame(objectName="monitor")
        grid = QGridLayout(panel)
        grid.setContentsMargins(22, 18, 22, 18)
        grid.setVerticalSpacing(11)
        self.phase = QLabel(objectName="phase")
        self.phase.setWordWrap(True)
        self.percent = QLabel("0%", objectName="percent")
        self.progress = QProgressBar()
        self.progress.setRange(0, 1000)
        self.progress.setTextVisible(False)
        self.info = QLabel()
        self.hash = QLabel("—", objectName="hash")
        self.hash.setTextInteractionFlags(Qt.TextSelectableByMouse)
        self.stats = QLabel()
        self.stats.setWordWrap(True)
        self.stats.setTextFormat(Qt.PlainText)
        self.info.setTextFormat(Qt.PlainText)
        self.info.setWordWrap(True)
        grid.addWidget(self.phase, 0, 0)
        grid.addWidget(self.percent, 0, 1, Qt.AlignRight)
        grid.addWidget(self.progress, 1, 0, 1, 2)
        grid.addWidget(self.info, 2, 0)
        grid.addWidget(self.hash, 2, 1, Qt.AlignRight)
        grid.addWidget(self.stats, 3, 0, 1, 2)
        root.addWidget(panel, 1)
        footer = QHBoxLayout()
        self.note = QLabel(objectName="muted")
        self.note.setWordWrap(True)
        self.note.setTextFormat(Qt.PlainText)
        footer.addWidget(self.note, 1)
        self.start = QPushButton(objectName="go")
        # Keep the action readable when an async completion changes the
        # shorter "Cancel" caption back to "Start update".
        self.start.setMinimumWidth(max(160, self.start.fontMetrics().horizontalAdvance("Start update") + 68))
        self.start.clicked.connect(self.action)
        footer.addWidget(self.start)
        root.addLayout(footer)
        self.device.currentIndexChanged.connect(self.enable)
        self.translate(False, initial=True)
        if simulate:
            self.device.addItem("FastOTA-C3 · SIM-01", "SIM-01")
            self.device.setCurrentIndex(0)
        self.enable()

    def t(self, zh, en):
        return en if self.en else zh

    def translate(self, checked=False, initial=False):
        if not initial:
            self.en = not self.en
        t = self.t
        self.platform.setText(
            t("离线模拟", "OFFLINE SIMULATION") if self.simulate else "ESP32-C3   /   BLE"
        )
        self.language.setText(t("English", "简体中文"))
        for label, title in zip(
            self.labels,
            t(
                ["目标设备", "应用固件", "差分包", "XZ01 预制包", "传输模式"],
                ["Device", "Firmware", "Delta", "XZ01 sidecar", "Mode"],
            ),
        ):
            label.setText(title)
        self.scan.setText(t("扫描设备", "Scan"))
        self.device.setPlaceholderText(t("扫描并选择设备", "Scan and select a device"))
        for button in self.browse:
            button.setText(t("选择文件", "Browse"))
        self.bin.setPlaceholderText(
            t("内置模拟固件", "Built-in sample")
            if self.simulate
            else t("完整应用固件 .bin", "Complete application .bin")
        )
        self.delta.setPlaceholderText(t("可选  ·  .dp 或 .dp2", "Optional  ·  .dp or .dp2"))
        self.xz.setPlaceholderText(t("可选  ·  .fxz", "Optional  ·  .fxz"))
        index = max(0, self.mode.currentIndex())
        self.mode.clear()
        self.mode.addItems(
            t(
                ["自动压缩", "原始 RAW", "仅 ZL01", "完整固件", "仅差分"],
                ["Auto compress", "Raw", "ZL01 only", "Full image", "Delta only"],
            )
        )
        self.mode.setCurrentIndex(index)
        self.window_label.setText(t("窗口", "Window"))
        self.reboot.setText(t("完成后立即重启", "Reboot immediately"))
        if self.result:
            self.on_event(*self.result)
        else:
            self.reset()
        self.enable()

    def reset(self):
        self.result = None
        t = self.t
        self.phase.setText(t("等待开始", "Standby"))
        self.percent.setText("0%")
        self.progress.setValue(0)
        self.info.setText(t("固件摘要   /   SHA-256", "Image digest   /   SHA-256"))
        self.hash.setText("—")
        self.stats.setText(
            t("传输速度与耗时将在这里显示。", "Speed and elapsed time will appear here.")
        )
        self.note.setText(
            t("模拟器自动确认，不会访问蓝牙。", "Simulated button press. Bluetooth is off-line.")
            if self.simulate
            else t(
                "核对摘要后，按板上的确认键。", "Check the digest before pressing the board button."
            )
        )

    def pick(self, field):
        path, _ = QFileDialog.getOpenFileName(
            self,
            field.placeholderText(),
            "",
            "Firmware (*.bin)"
            if field is self.bin
            else "XZ01 sidecar (*.fxz)"
            if field is self.xz
            else "Delta (*.dp *.dp2)",
        )
        if path:
            field.setText(path)

    def enable(self):
        busy = self.job is not None
        for widget in (
            self.device,
            self.scan,
            self.bin,
            self.delta,
            self.xz,
            *self.browse,
            self.mode,
            self.window,
            self.reboot,
            self.language,
        ):
            widget.setEnabled(not busy)
        self.start.setText(self.t("取消", "Cancel") if busy else self.t("开始升级", "Start update"))
        self.start.setEnabled(
            self.job.options is not None
            if busy
            else bool(self.device.currentData() and (self.bin.text() or self.simulate))
        )

    def action(self):
        if self.job:
            self.job.stop.set()
            self.start.setEnabled(False)
            self.phase.setText(self.t("正在取消…", "Cancelling…"))
            return
        self.launch(
            (
                self.device.currentData(),
                self.bin.text(),
                self.delta.text(),
                self.xz.text(),
                ("auto", "raw", "zlib", "full", "delta")[self.mode.currentIndex()],
                self.window.value(),
                self.reboot.isChecked(),
            )
        )

    def launch(self, options):
        self.reset()
        self.phase.setText(
            self.t("正在连接…", "Connecting…") if options else self.t("正在扫描…", "Scanning…")
        )
        if options is None:
            self.device.clear()
        self.job = Job(self.simulate, options)
        self.job.event.connect(self.on_event)
        self.job.finished.connect(self.finish)
        self.enable()
        self.job.start()

    def finish(self):
        self.job.deleteLater()
        self.job = None
        self.enable()

    def closeEvent(self, event):
        if self.job:
            event.ignore()
            self.note.setText(
                self.t("请待任务结束后关闭。", "Wait for the task to finish before closing.")
            )
        else:
            event.accept()

    def on_event(self, event, d):
        t = self.t
        if event in ("error", "cancelled", "ready"):
            self.result = (event, d)
        if event == "devices":
            for name, address in d["items"]:
                self.device.addItem(f"{name}  ·  {address}", address)
            self.device.setCurrentIndex(-1)
            self.phase.setText(
                t("请选择设备", "Choose a device")
                if d["items"]
                else t("未发现设备", "No devices found")
            )
        elif event == "warning":
            self.note.setText(d["message"])
        elif event == "plan":
            self.hash.setText(d["digest"])
            self.info.setText(f"{d['product']}   ·   {d['version']}   /   {d['codec']}")
            self.stats.setText(f"{d['size']:,} B   →   {d['wire']:,} B")
        elif event == "confirm":
            self.phase.setText(
                t("等待模拟确认", "Simulating confirmation")
                if self.simulate
                else t("核对右侧摘要，按板上确认键", "Check digest and press the board button")
            )
        elif event == "receive":
            self.phase.setText(t("正在传输", "Transferring"))
            self.packet = f"{d['payload']} B × {d['window']}"
        elif event == "progress":
            fraction = d["ack"] / d["total"]
            self.percent.setText(f"{int(fraction * 100)}%")
            self.progress.setValue(int(fraction * 1000))
            self.stats.setText(
                f"{d['ack']:,} / {d['total']:,} B     ·     {d['wire_KiB_s']} KiB/s     ·     {self.packet}"
            )
        elif event == "verify":
            self.phase.setText(t("板端校验中", "Verifying on board"))
            self.start.setEnabled(False)
        elif event == "ready":
            self.phase.setText(t("校验通过，已选定启动分区", "Verified · Boot slot selected"))
            self.stats.setText(
                f"BEGIN → READY   {d['begin_ready_s']:.2f} s     ·     RECEIVE → READY   {d['receive_ready_s']:.2f} s     ·     {d['wire_KiB_s']} KiB/s"
            )
            self.note.setText(
                t("离线模拟完成。", "Offline simulation complete.")
                if self.simulate
                else t("首次启动自检仍需在设备上确认。", "First-boot self-test remains unverified.")
            )
        elif event in ("error", "cancelled"):
            self.phase.setText(
                t("升级中止", "Stopped") if event == "error" else t("已取消", "Cancelled")
            )
            self.stats.setText(d.get("message", t("会话已结束。", "Session ended.")))
            self.note.setText(
                t("检查设备和文件后重新开始。", "Check the device and files before restarting.")
            )


FONT_DIR = Path(__file__).resolve().parent / "fonts"
TEXT_CHECK = "FastOTA 0123456789 简体中文 选择文件 自动压缩 蓝牙固件升级确认"


def can_render(font):
    # Test the actual shaped runs. A valid PNG may contain only missing-glyph boxes.
    layout = QTextLayout(TEXT_CHECK, font)
    layout.beginLayout()
    line = layout.createLine()
    if line.isValid():
        line.setLineWidth(10000)
    layout.endLayout()
    glyphs = [g for run in layout.glyphRuns() for g in run.glyphIndexes()]
    return bool(glyphs) and all(glyphs)


def configure_text(app, force=False):
    font = app.font()
    if not force and can_render(font):
        return True
    families = []
    for filename in ("FastOTAInterface-Regular.ttf", "FastOTAInterface-Bold.ttf"):
        handle = QFontDatabase.addApplicationFont(str(FONT_DIR / filename))
        if handle >= 0:
            families.extend(QFontDatabase.applicationFontFamilies(handle))
    if "FastOTA Interface" not in families:
        return False
    font.setFamilies(["FastOTA Interface", *font.families()])
    app.setFont(font)
    return can_render(app.font())


def main():
    if sys.platform == "win32" and os.getenv("QT_QPA_PLATFORM") == "offscreen":
        os.environ.setdefault("QT_QPA_FONTDIR", str(FONT_DIR))
    app = QApplication(sys.argv)
    smoke = "--smoke-test" in sys.argv
    ready = configure_text(app, force=smoke and "--fallback-font" in sys.argv)
    if smoke and not ready:
        return 3
    app.setStyle("Fusion")
    app.setStyleSheet(STYLE)
    window = Window(
        smoke or "--simulate" in sys.argv,
        "--en" in sys.argv
        or ("--zh" not in sys.argv and QLocale.system().language() != QLocale.Chinese),
    )
    window.show()
    if smoke:
        if not all(can_render(widget.font()) for widget in (window.start, window.bin, window.phase)):
            return 3
        if "--check-backend" in sys.argv:
            check_backend()
        if "--snapshot" in sys.argv:
            index = sys.argv.index("--snapshot") + 1
            if index >= len(sys.argv):
                return 2
            path = Path(sys.argv[index])
            app.processEvents()
            if path.exists() or path.suffix != ".png" or not window.grab().save(str(path), "PNG"):
                return 1
        window.start.click()
        if window.job is None:
            return 1
        window.job.finished.connect(
            lambda: app.exit(0 if window.result and window.result[0] == "ready" else 1)
        )
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
