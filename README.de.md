# FastOTA · Bluetooth-LE-Updates für den ESP32-C3

[English](README.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md) · [Español](README.es.md) · **Deutsch**

[Downloads](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [Installation und FBL-Start](docs/installation.md) · [Messungen](docs/benchmarks.md) · [Protokoll](docs/protocol.md)

FastOTA aktualisiert die Anwendung auf einem ESP32-C3 ausschließlich über Bluetooth LE. Während des Empfangs entpackt der Controller das vollständige Abbild oder rekonstruiert es aus einem Delta. Er löscht und beschreibt den inaktiven A/B-Slot und liest die Daten zur Kontrolle zurück. Erst nach der vollständigen Prüfung wechselt der Startslot. Schlägt der Selbsttest beim ersten Start fehl, kann der Bootloader zur letzten funktionierenden Version zurückkehren. Ein WLAN und eine temporäre Download-Partition sind überflüssig.

## Die schnellsten Einstellungen in unseren Tests

Ein Mac mit Apple M4 übertrug startfähige Abbilder von **1.894 KiB** an einen ESP32-C3 mit 4 MiB Flash. Angegeben ist jeweils der Median aus drei Läufen mit dem Release-Kandidaten von BEGIN bis READY einschließlich Prüfung und Slot-Auswahl. Der Prüfstand akzeptierte nur vorab festgelegte Testabbilder. Gerätesuche, Verbindungsaufbau, manuelle Freigabe, Neustart und Selbsttest benötigen zusätzliche Zeit.

| Ausgangslage | Übertragene Bytes | Median | Profil |
|---|---:|---:|---|
| Kleine Änderung, ähnlicher Inhalt im Zielslot | 41.825 | **2,116 s** | DP02, Standard |
| Vollständiges Abbild mit stark redundanten Tabellen, leerer Slot | 296.924 | **4,865 s** | XZ01, Standard |
| Vollständiges Abbild mit Programmcode, belegter Slot | 774.368 | **10,264 s** | XZ01, XMC-D |
| Unkomprimierte Daten mit hoher Entropie | 1.939.456 | **23,972 s** | RAW, XMC-D |

Der beste der drei Läufe mit Programmcode dauerte 10,159 s. Ob fünf Sekunden möglich sind, hängt von der Komprimierbarkeit und vom vorherigen Inhalt des Zielslots ab. Die Werte gelten für diesen Aufbau. Die [Messdaten](bench/results) enthalten auch Tests mit vollen 1.984-KiB-Slots, 16 aufeinanderfolgenden A/B-Wechseln und reinen Funkübertragungen.

## Erstes Update

1. Die [Installationsanleitung](docs/installation.md) lesen, Hardware und Speicheraufteilung prüfen und den bisherigen Flash-Inhalt sichern. Auf einem passenden Entwicklungsboard zunächst `embedded` über USB installieren.
2. Das Board normal starten. **BOOT (GPIO9) mindestens 1,2 Sekunden** gedrückt halten und loslassen. Das Board startet den Firmware-Loader (FBL) und meldet sich als `FastOTA-C3`. Während des Neustarts BOOT losgelassen lassen.
3. Im Sender das Gerät anhand seiner Kennung auswählen. Die vollständige `.bin`-Datei der neuen Anwendung laden. Wahlweise eine `.fxz`-Datei oder ein zur installierten Version passendes `.dp2`-Paket hinzufügen. Die Übertragung im Automatikmodus starten.
4. Alle 16 Hexadezimalstellen des angezeigten Hashwerts auf dem Board und dem vertrauenswürdigen Sender vergleichen. Bei Übereinstimmung GPIO9 kurz drücken und loslassen. Langes Drücken bricht das Update vor der endgültigen Auswahl ab.
5. Auf **READY** warten und das Board neu starten oder acht Sekunden warten. Nach dem Selbsttest muss die Konsole **VALID** melden. Bei einem Verbindungsabbruch zuerst den aktiven Slot prüfen und das Update gegebenenfalls neu beginnen.

| Profil | Je A/B-Slot | Einsatz |
|---|---:|---|
| embedded | 1.984 KiB | Alle Funktionen, Wartungsmodus über Software oder Taste |
| minimal | 1.984 KiB | Kleiner Empfänger mit RAW, ZL01, DP01 und DP02 |
| fbl | 1.792 KiB | Eigene TEST-Partition mit 384 KiB, kein BLE-Stack in der Anwendung erforderlich |

Beim unabhängigen FBL GPIO3 vor dem Reset auf Low legen und nach dem Loslassen von RESET noch zwei Sekunden auf Low halten. Die Bestätigung erfolgt weiterhin über GPIO9. Dieses Profil hat eine eigene Partitionstabelle und Produktkennung. Über BLE nur die Anwendung übertragen. Der Loader selbst und das komplette Werksabbild sind dafür ungeeignet.

## Sender und Vorbereitung

[Windows und Linux](clients/desktop/README.md) verwenden Qt und Bleak. [macOS und iOS](clients/apple/README.md) nutzen SwiftUI und CoreBluetooth. Vor der Installation auf einem iPhone in Xcode ein Entwicklerteam für die Signatur auswählen. Für [Android ab Version 8](clients/android/README.md) gibt es eine native Java-App. Auf Apple-Geräten kann RV01 die Übertragung großer Dateien beschleunigen. Bei kleinen Änderungen ist eine direkte Verbindung häufig schneller.

```sh
python3 tools/compress.py --best new.bin
python3 tools/pack.py old.bin new.bin --format both
./fastota --scan --timeout 15
./fastota --device UUID --bin new.bin --xz new.fxz --mode full --turbo --reboot
```

Komprimierte Daten und Patches bereits bei der Veröffentlichung vorbereiten und die vollständige `.bin` aufbewahren. SHA-256 erkennt Übertragungsfehler, bestätigt aber allein nicht die Identität des Herausgebers. Nur vertrauenswürdige Dateien verwenden. Für den Produkteinsatz Signaturen, Secure Boot und den anwendungsspezifischen Selbsttest einplanen.

Die eigenen Projektteile stehen unter einer [angepassten MIT-NC-Lizenz](LICENSE) für nichtkommerzielle Zwecke. Kommerzielle Nutzung erfordert eine gesonderte Erlaubnis. Diese Einschränkung weicht von der MIT-Lizenz ab und erfüllt die [Open-Source-Definition der OSI](https://opensource.org/osd) nicht. Für [Fremdkomponenten](NOTICE.md) gelten deren eigene Lizenzen.
