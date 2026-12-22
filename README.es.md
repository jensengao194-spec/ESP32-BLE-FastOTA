# FastOTA · Actualizaciones por Bluetooth LE para ESP32-C3

[English](README.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md) · **Español** · [Deutsch](README.de.md)

[Descargas](https://github.com/jensengao194-spec/ESP32-BLE-FastOTA/releases/latest) · [Instalación y arranque del FBL](docs/installation.md) · [Mediciones](docs/benchmarks.md) · [Protocolo](docs/protocol.md)

**Actualización del código FT2.** El receptor integrado solicita una MTU de 498, agrupa las notificaciones de progreso y planifica el borrado de la partición inactiva con [PE01](docs/protocol.md#pe01-erase-planning). La configuración predeterminada exige confirmación física antes del borrado. [Compile esta revisión desde el código fuente](docs/installation.md). Las mediciones anteriores corresponden a las versiones evaluadas.

FastOTA actualiza la aplicación del ESP32-C3 usando únicamente Bluetooth LE. A medida que llegan los datos, el dispositivo reconstruye la imagen, borra y programa la partición inactiva y lee cada bloque para verificarlo. Al final comprueba de nuevo la imagen completa y selecciona la nueva partición de arranque. Si falla el primer arranque, puede recuperar la versión anterior. No hace falta Wi-Fi ni una partición temporal.

## Un archivo de aplicación con compresión automática

Selecciona la aplicación completa de ESP-IDF en formato `.bin` y deja el modo automático. El cliente la comprime localmente con XZ01 o ZL01 si la placa lo admite y reduce el tamaño. El archivo `.fxz` es opcional. También puedes añadir un parche compatible.

La aplicación `embedded` de esta versión pasó de **372.896 a 212.448 bytes**. Con el receptor genérico, la mediana fue de **4,995 s** en conexión directa desde el Mac y **3,121 s** con RV01. Las [seis pruebas](bench/results/v1.1-app.csv) terminaron en VALID con una lectura USB idéntica. Se midieron tres transferencias por modalidad, de BEGIN a READY con el destino autorizado de antemano. Se excluyen la conexión, la confirmación manual y el reinicio.

En `embedded` y `minimal` puedes llamar a `fastota_enter_fbl()` desde una tarea de confianza. En el ejemplo también puedes escribir `fbl` y pulsar Intro en la consola USB local. Tras cinco reinicios consecutivos por watchdog de la misma aplicación confirmada, se invalida la partición defectuosa y se arranca la copia verificada. Si no hay una copia válida, se mantiene el modo de recuperación.

## Primera actualización

1. Consulta la [guía de instalación](docs/installation.md), comprueba la placa y guarda una copia de la memoria original. Para empezar, instala por USB el perfil `embedded` en una placa de desarrollo compatible.
2. Deja que arranque. Mantén pulsado **BOOT (GPIO9) durante al menos 1,2 segundos** y suéltalo. La placa se reinicia en el cargador de firmware (FBL) y anuncia `FastOTA-C3`. Deja BOOT suelto durante el reinicio.
3. Busca la placa desde el cliente y selecciona su identificador. Elige el archivo `.bin` completo de la aplicación. Puedes añadir el `.fxz` correspondiente o un parche `.dp2` para la versión instalada. Inicia la actualización en modo automático.
4. Compara los 16 dígitos hexadecimales que aparecen en la consola de la placa y en el cliente de confianza. Si coinciden, pulsa GPIO9 brevemente y suéltalo. Una pulsación larga permite cancelar antes de confirmar el cambio de partición.
5. Espera a **READY**. Reinicia la placa o espera ocho segundos. Comprueba que aparece **VALID** después de la prueba del primer arranque. Si se interrumpe la conexión, comprueba la versión activa antes de empezar de nuevo.

| Perfil | Capacidad de cada partición A/B | Uso |
|---|---:|---|
| embedded | 1.984 KiB | Todas las funciones y entrada al FBL por software o por botón |
| minimal | 1.984 KiB | Receptor reducido compatible con RAW, ZL01, DP01 y DP02 |
| fbl | 1.792 KiB | Cargador independiente de 384 KiB en TEST. La aplicación no necesita la pila BLE |

Con el cargador independiente, lleva GPIO3 a nivel bajo antes de reiniciar y mantenlo así dos segundos después de soltar RESET. La confirmación sigue usando GPIO9. El perfil independiente tiene su propia tabla de particiones e identificador de producto. Envía únicamente la aplicación por BLE. El cargador, la tabla y la imagen de fábrica quedan fuera de la actualización.

## Configuraciones más rápidas en las pruebas sintéticas

Usamos un Mac con Apple M4 y un ESP32-C3 con 4 MiB de memoria flash. Cada imagen de **1.894 KiB** podía arrancar en la placa. La tabla muestra la mediana de tres pruebas de la versión candidata por caso, desde BEGIN hasta READY. En el laboratorio se autorizaron previamente solo las imágenes de prueba previstas. El descubrimiento, la conexión, la confirmación manual, el reinicio y la autocomprobación requieren tiempo adicional.

| Caso | Bytes enviados | Mediana | Perfil |
|---|---:|---:|---|
| Cambio pequeño con datos similares en destino | 43.860 | **2,107 s** | DP02 genérico |
| Imagen completa con tablas repetitivas y destino borrado | 296.924 | **4,877 s** | XZ01 genérico |
| Imagen completa con código y destino ocupado | 774.368 | **10,008 s** | XZ01 XMC-D |
| Datos de alta entropía sin comprimir | 1.939.456 | **22,756 s** | RAW XMC-D |

La mejor de las tres pruebas con código tardó 9,916 s. Bajar de cinco segundos depende de la compresibilidad y del contenido previo de la memoria. Las cifras corresponden a este equipo. Los [registros](bench/results) incluyen pruebas con los 1.984 KiB de una partición, cambios A/B consecutivos y mediciones del enlace sin escritura en flash.

## Clientes y preparación de archivos

[Windows y Linux](clients/desktop/README.md) usan Qt y Bleak. [macOS e iOS](clients/apple/README.md) usan SwiftUI y CoreBluetooth. Para instalar en un iPhone, configura tu equipo de firma en Xcode. [Android 8 o posterior](clients/android/README.md) dispone de una aplicación Java. En los clientes Apple, RV01 puede ahorrar tiempo con imágenes grandes. Para parches pequeños suele convenir una conexión directa.

```sh
./fastota --check --bin new.bin
./fastota --scan --timeout 15
./fastota --device UUID --bin new.bin --reboot
```

Puedes preparar un archivo comprimido o parches durante la publicación. Conserva el `.bin` original. El resumen SHA-256 permite detectar daños, pero por sí solo no autentica al editor. Utiliza archivos de confianza y adapta la firma, el arranque seguro y el diagnóstico de la aplicación antes de desplegar el sistema.

El código original se publica con una [licencia MIT-NC propia para uso no comercial](LICENSE). El uso comercial requiere permiso adicional. La restricción difiere de la licencia MIT estándar y queda fuera de la [definición de la OSI](https://opensource.org/osd). Los [componentes de terceros](NOTICE.md) conservan sus licencias.
