# FastOTA · Actualizaciones por Bluetooth LE para ESP32-C3

[English](README.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md) · **Español** · [Deutsch](README.de.md)

[Descargas](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [Instalación y arranque del FBL](docs/installation.md) · [Mediciones](docs/benchmarks.md) · [Protocolo](docs/protocol.md) · [Guía para IA](README.ai.md) · [Android RC5 · XMC-D](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/tag/v1.3.0-rc.5)

**Actualización completa de 1,99 MB en menos de 11 s en las cinco pruebas**

Con la conexión BLE preparada, hicimos cinco actualizaciones por imagen desde Android al ESP32-C3. De BEGIN a READY, la aplicación real tardó **3,516 s** de media. La imagen con cuatro PNG tardó **10,713 s** de media y **10,588 s** en la mejor prueba. Los datos comprimidos se transfirieron a **148,17 kB/s** de media. Con el tamaño original, la velocidad efectiva fue de **185,53 kB/s** de media y alcanzó **187,71 kB/s**. Los tiempos excluyen la compresión previa, la conexión, la confirmación manual y el reinicio. Los datos de Mac corresponden a pruebas anteriores.

![FastOTA · ESP32-C3 Super Mini · Android TX18 · Actualización completa de 1,99 MB en menos de 11 s en las cinco pruebas](docs/images/fastota-esp32-c3-super-mini.png)

TX18 es experimental y requiere una memoria XMC-D de 4 MiB verificada (JEDEC `46 40 16`). Comprueba la alimentación, la antena y la normativa local de radiofrecuencia. [Mediciones](docs/benchmarks.md#android-rc5-benchmarks)

Instala FastOTA una vez por USB. Después puedes actualizar el ESP32-C3 por Bluetooth desde el ordenador o el móvil. Selecciona un solo archivo de aplicación `.bin` y deja activada la compresión automática. La placa escribe en la partición inactiva y solo cambia de aplicación tras verificarla. No hace falta Wi-Fi.

**Nuevo en 1.2** · Si no puedes acceder a BOOT, [configura tu propia clave pública](docs/signed-entry.md) para iniciar la actualización desde Python. Los binarios publicados siguen requiriendo el botón.

**¿No aparece la placa?** Espera a que arranque, mantén pulsado BOOT durante al menos 1,2 segundos y suéltalo. Cuando se reinicie, busca `FastOTA-C3`. Deja BOOT suelto durante el reinicio.

## Primera instalación

Abre [Descargas → Assets](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest). La demo requiere un ESP32-C3 de 4 MiB, revisión v0.3 o posterior, con USB Serial/JTAG y BOOT en GPIO9.

1. **Para la placa**, descarga `FastOTA-C3-embedded.zip`. La instalación inicial sobrescribe el gestor de arranque y la tabla de particiones. [Haz una copia de seguridad y sigue la guía](docs/installation.md) para grabar la carpeta `factory/` por USB.
2. **Para enviar la actualización**, descomprime el paquete x64 de [Windows o Linux](clients/desktop/README.md), abre FastOTA.app en un [Mac con Apple silicon](clients/apple/README.md) o instala el APK de depuración en [Android](clients/android/README.md). En un [iPhone](clients/apple/README.md) debes firmar la aplicación con Xcode. El paquete del simulador solo funciona en el simulador.

## Actualizaciones por Bluetooth

1. Entra en modo de actualización con BOOT o escribe `fbl` y pulsa Intro en la consola USB a 115200 baudios.
2. Comprueba el identificador de la placa y elige **`ota/fastota_demo.bin`** del paquete de destino. Puedes practicar con la misma versión. Inicia el envío en modo automático.
3. Cuando aparezca `FastOTA CONFIRM`, compara los 16 dígitos hexadecimales de la consola y del emisor de confianza. Pulsa y suelta BOOT brevemente solo si coinciden.
4. `READY` indica que la placa ha verificado la imagen y seleccionado la partición. Reinicia o espera unos ocho segundos. **`FastOTA VALID`** confirma que la aplicación ha superado la prueba de arranque.

Si se corta la transferencia, vuelve a empezar. Si pierdes la conexión al final, comprueba primero qué versión ha arrancado.

## Otras configuraciones

`embedded` y `minimal` tienen dos particiones de 1.984 KiB cada una. La versión ligera omite XZ y la conexión inversa. La versión `fbl` reserva 384 KiB para el cargador independiente y 1.792 KiB por aplicación. Mantén GPIO3 a nivel bajo durante el reinicio y al menos dos segundos después de soltar RESET. Confirma con GPIO9 y envía `ota/fastota_app.bin`. No mezcles archivos de fábrica de distintas configuraciones.

En [seis pruebas con la versión 1.1.0](bench/results/v1.1-app.csv), una aplicación de 372.896 bytes ocupó 212.448 bytes por Bluetooth. Las medianas de tres envíos desde un Mac fueron 4,995 s en modo directo y 3,121 s en Turbo, sin búsqueda, conexión, confirmación manual ni reinicio. FT2 agrupa las notificaciones y adelanta el borrado durante la recepción. [Mediciones](docs/benchmarks.md) · [Integración](docs/installation.md#building-and-integrating)

## Licencia

El trabajo original usa [MIT + NO CLAUDE (MITNC-1.0)](LICENSE). Los usuarios independientes pueden hacer uso comercial conforme a sus condiciones. La sección 2 define las partes excluidas, entre ellas Anthropic, y las condiciones de redistribución. [Los componentes de terceros](NOTICE.md) conservan sus licencias.
