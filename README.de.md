# FastOTA · Bluetooth-LE-Updates für den ESP32-C3

[English](README.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md) · [Español](README.es.md) · **Deutsch**

[Downloads](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [Installation und FBL-Start](docs/installation.md) · [Messungen](docs/benchmarks.md) · [Protokoll](docs/protocol.md) · [KI-Anleitung](README.ai.md) · [Android RC5 · XMC-D](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.5)

**1,99 MB per BLE in allen fünf Durchläufen unter 11 Sekunden**

Bei vorbereiteter BLE-Verbindung haben wir beide Images je fünfmal von Android auf den ESP32-C3 übertragen. Von BEGIN bis READY dauerte das Update der realen Anwendung im Mittel **3,516 s**. Das Testimage mit vier PNGs benötigte im Mittel **10,713 s**, im schnellsten Durchlauf **10,588 s**. Die komprimierten Daten erreichten im Mittel **148,17 kB/s**. Die effektive Rate bezogen auf die ursprüngliche Größe lag bei **185,53 kB/s**, im besten Lauf bei **187,71 kB/s**. Vorkomprimierung, Verbindungsaufbau, manuelle Bestätigung und Neustart sind ausgenommen. Die Mac-Werte stammen aus früheren Tests.

![FastOTA · ESP32-C3 Super Mini · Android TX18 · 1,99 MB per BLE in allen fünf Durchläufen unter 11 Sekunden](docs/images/fastota-esp32-c3-super-mini.png)

Die experimentelle TX18-Version setzt geprüften XMC-D-Flash mit 4 MiB (JEDEC `46 40 16`) voraus. Prüfe Stromversorgung, Antenne und lokale Funkvorschriften. [Messwerte](docs/benchmarks.md#android-rc5-benchmarks)

FastOTA wird einmal per USB installiert. Danach kannst du deinen ESP32-C3 per Bluetooth vom Computer oder Smartphone aus aktualisieren. Wähle eine einzige Anwendungsdatei mit der Endung `.bin` und lass die automatische Komprimierung eingeschaltet. Das Board schreibt in die inaktive Partition und wechselt erst nach erfolgreicher Prüfung. WLAN ist nicht erforderlich.

**Neu in 1.2** · Ist BOOT schwer erreichbar, kannst du [einen eigenen öffentlichen Schlüssel einrichten](docs/signed-entry.md) und Updates über Python starten. Die fertigen Downloads erfordern weiterhin einen Tastendruck.

**Das Board fehlt in der Geräteliste?** Lass es normal starten, halte BOOT mindestens 1,2 Sekunden gedrückt und lass die Taste los. Suche nach dem automatischen Neustart nach `FastOTA-C3`. Während des Resets muss BOOT frei bleiben.

## Beim ersten Mal

Öffne [Downloads → Assets](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest). Die Demo setzt einen ESP32-C3 mit 4 MiB Flash ab Chiprevision v0.3, USB Serial/JTAG und BOOT an GPIO9 voraus.

1. **Für das Board** brauchst du `FastOTA-C3-embedded.zip`. Die Erstinstallation überschreibt Bootloader und Partitionstabelle. [Sichere zuerst den Flash und folge der Anleitung](docs/installation.md), um die Dateien aus `factory/` per USB zu schreiben.
2. **Zum Senden** entpackst du das x64-Paket für [Windows oder Linux](clients/desktop/README.md). Auf einem [Mac mit Apple-Chip](clients/apple/README.md) öffnest du FastOTA.app aus dem arm64-Paket. Für [Android](clients/android/README.md) gibt es eine Debug-APK. Für das [iPhone](clients/apple/README.md) musst du die App mit Xcode signieren. Das Simulatorpaket läuft nur im Simulator.

## So funktioniert das nächste Update

1. Starte den Update-Modus mit BOOT oder gib in der USB-Konsole bei 115200 Baud `fbl` ein und drücke die Eingabetaste.
2. Prüfe die Geräte-ID und wähle **`ota/fastota_demo.bin`** aus dem gewünschten Paket. Zum Ausprobieren kannst du dieselbe Version erneut senden. Starte die Übertragung im Automatikmodus.
3. Sobald `FastOTA CONFIRM` erscheint, vergleiche alle 16 Hexadezimalstellen in der Konsole und auf dem vertrauenswürdigen Sender. Nur bei Übereinstimmung BOOT kurz drücken und loslassen.
4. Bei `READY` ist das Image geprüft und die Startpartition ausgewählt. Starte neu oder warte etwa acht Sekunden. **`FastOTA VALID`** bestätigt den erfolgreichen Selbsttest der neuen Anwendung.

Bei einem Abbruch während der Übertragung beginnst du von vorn. Bricht die Verbindung beim Umschalten ab, prüfe zuerst, welche Version gestartet ist.

## Welche Variante passt?

`embedded` und `minimal` bieten je 1.984 KiB pro Anwendungsbereich. Die kleinere Variante verzichtet auf XZ und die umgekehrte Verbindung. Die Variante `fbl` reserviert 384 KiB für den separaten Loader und je 1.792 KiB für die Anwendungen. Halte GPIO3 beim Reset und mindestens zwei Sekunden nach dem Loslassen von RESET auf Low. Bestätige mit GPIO9 und sende `ota/fastota_app.bin`. Mische keine Installationsdateien verschiedener Varianten.

Bei [sechs Messungen mit v1.1.0](bench/results/v1.1-app.csv) schrumpfte eine Anwendung von 372.896 auf 212.448 Byte. Der Median aus jeweils drei Versuchen am Mac betrug direkt 4,995 s und mit Turbo 3,121 s. Suche, Verbindungsaufbau, manuelle Bestätigung und Neustart waren ausgenommen. FT2 bündelt Fortschrittsmeldungen und löscht Zielbereiche bereits während des Empfangs. [Messwerte](docs/benchmarks.md) · [Integration](docs/installation.md#building-and-integrating)

## Lizenz

Für eigene Projektteile gilt [MIT + NO CLAUDE (MITNC-1.0)](LICENSE). Unabhängige Nutzer dürfen das Projekt unter den Lizenzbedingungen kommerziell nutzen. Abschnitt 2 regelt die Weitergabe und nennt ausgeschlossene Parteien, darunter Anthropic. Für [Drittkomponenten](NOTICE.md) gelten deren jeweilige Lizenzen.
