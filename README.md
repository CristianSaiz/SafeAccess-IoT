# SafeAccess-IoT

* **Asignatura:** Sistemas Basados en Computador (SBC), ETSISI, Universidad Politécnica de Madrid
* **Grupo:** SBC26T06 — Ana Cuevas, Cristian Saiz
* **Plataforma:** ESP32-WROOM-32 (4 MB de flash), ESP-IDF sobre FreeRTOS

SafeAccess-IoT es un control de acceso para una puerta. Un sensor PIR detecta movimiento y un sensor ultrasónico HC-SR04 lo confirma solo si hay algo a menos de 100 cm, lo que descarta falsas alarmas. Una fotorresistencia (LDR) detecta si alguien tapa el sensor. La cerradura se abre con un PIN de 4 dígitos desde un mando infrarrojo o con una orden remota desde ThingsBoard.

Ante una intrusión, un sabotaje o una llamada al timbre, el ESP32 descarga una foto de un móvil que hace de cámara IP y la envía a Telegram. El estado se muestra en una pantalla OLED y se publica en ThingsBoard por MQTT.

---

## 1. Hardware y conexiones

<p align="center">
  <img src="docs/img/diagrama_fisico.png" alt="Diagrama de bloques de SafeAccess-IoT" width="850">
</p>

| GPIO | Macro (`pinout.h`) | Elemento | Notas |
| :--- | :--- | :--- | :--- |
| 34 | `PIN_LDR_ADC_CHAN` | LDR (ADC1, canal 6) | Divisor: LDR a 3,3 V y 10 kΩ a GND. Menos luz, menos tensión. Se usa ADC1 porque el ADC2 no se puede leer con el Wi-Fi activo. |
| 13 | `PIN_PIR_SENSOR` | PIR | Interrupción por flanco de subida, pull-down interna. |
| 17 | `PIN_HC_TRIG` | HC-SR04 (disparo) | Pulso de 10 µs. |
| 16 | `PIN_HC_ECHO` | HC-SR04 (eco) | El eco es de 5 V: divisor de 1 kΩ y 2,2 kΩ (unos 3,4 V). |
| 4 | `PIN_IR_RECEIVER` | Receptor IR (TSOP1838) | Pulsos capturados con el periférico RMT y decodificados por software (NEC). |
| 19 | `PIN_DOORBELL_BTN` | Pulsador del timbre | Interrupción por flanco de bajada, pull-up interna. |
| 21 / 22 | `PIN_I2C_SDA` / `PIN_I2C_SCL` | OLED SH1106 / SSD1306 | I2C a 400 kHz, dirección 0x3C, pull-ups internas activadas. |
| 2 | `PIN_RELAY_LOCK` | Módulo de relé de la cerradura | Nivel alto = relé activado = cerradura abierta. Ver apartado 1.1. |
| 18 | `PIN_BUZZER_PWM` | Zumbador pasivo | Tonos generados con PWM (LEDC). |
| 25 | `PIN_LED_RED` | LED rojo | Armado o alarma. Resistencia de 330 Ω. |
| 26 | `PIN_LED_GREEN` | LED verde | Cerradura abierta. Resistencia de 330 Ω. |

La pantalla usa por defecto el desplazamiento de columna del SH1106 (`OLED_COL_OFFSET = 2` en `oled_ui.c`); con un SSD1306 hay que ponerlo a 0. Si la pantalla no responde al arrancar, el firmware sigue funcionando sin ella.

### 1.1 Relé, solenoide y fuente de 12 V (pendiente de probar)

El relé, el solenoide de 12 V y su fuente todavía no se han conectado. El comportamiento del firmware es este:

* Al arrancar, `hal_actuators_init()` pone GPIO 2 a nivel bajo (relé desactivado, cerradura cerrada).
* Un acceso autorizado pone GPIO 2 a nivel alto durante 5 s. El cierre se comprueba en cada iteración de la FSM, así que puede retrasarse hasta unos 0,2 s.
* El código supone un **módulo activo a nivel alto**. Con un módulo activo a nivel bajo, la cerradura quedaría abierta en reposo y se cerraría al conceder el acceso.

Montaje previsto: el contacto normalmente abierto del relé en serie con el solenoide y una fuente de 12 V independiente, con GND común al ESP32. Además, un diodo 1N4007 en antiparalelo con el solenoide (cátodo a +12 V) para absorber el pico al cortar la corriente.

Antes de conectar el solenoide conviene comprobar lo siguiente:

1. **Polaridad:** el módulo se activa con nivel alto y con los 3,3 V del ESP32.
2. **Pin de arranque:** GPIO 2 es un pin de arranque (*strapping*) y debe estar a nivel bajo o al aire durante el reset para poder flashear. Si el módulo lo fuerza a nivel alto, el flasheo fallará.
3. **Estabilidad:** el ESP32 no debe reiniciarse (*brownout*) al conmutar el relé.

Conviene probar primero solo el relé (debe sonar el clic y encenderse el LED verde durante 5 s) y después con el solenoide.

---

## 2. Arquitectura

El firmware reparte las tareas entre los dos núcleos. Core 1 se dedica al control físico y Core 0 a la red, de modo que las esperas de red no retrasan la FSM. `app_main` se ejecuta en Core 0, así que las interrupciones de GPIO, RMT e I2C se atienden en ese núcleo.

| Tarea | Núcleo | Prioridad | Pila | Función |
| :--- | :---: | :---: | :---: | :--- |
| `vTask_Security_FSM` | 1 | 10 | 4096 B | Máquina de estados, sensores, PIN IR, órdenes RPC y cerradura. |
| `vTask_OLED_UI` | 1 | 3 | 3072 B | Redibuja la pantalla cada 250 ms. |
| `vTask_WiFi_Mgr` | 0 | 6 | 4096 B | Conexión Wi-Fi y modo de configuración. |
| `vTask_MQTT_TB` | 0 | 5 | 4096 B | Telemetría y órdenes RPC de ThingsBoard. |
| `vTask_Telegram_Cam` | 0 | 5 | 8192 B | Foto de la cámara IP y envío a Telegram. |
| `vTask_OTA` | 0 | 4 | 8192 B | Actualización OTA. Hoy no se activa nunca (apartado 7). |

Comunicación entre tareas (`main/include/app_types.h`):

* **`q_gpio_events`** (10 elementos): la rutina de interrupción envía los eventos del PIR y del timbre a la FSM.
* **`q_telemetry_ui`** (1 elemento): la FSM escribe el último estado con `xQueueOverwrite()`. La OLED y MQTT lo leen con `xQueuePeek()`, sin vaciarla.
* **`q_telegram_alerts`** (4 elementos): alertas de la FSM a la tarea de Telegram. Si la cola está llena, la alerta se descarta.
* **`eg_system_events`:**
  * `WIFI_CONNECTED_BIT`: hay IP en modo STA.
  * `WIFI_FAILOVER_AP_BIT`: hay que activar el modo de configuración.
  * `RPC_OPEN_DOOR_BIT`: orden remota de apertura.
  * `OTA_REQUEST_BIT`: reservado; nada lo activa.

---

## 3. Máquina de estados (`security_fsm.c`)

En cada iteración del bucle, la FSM:

1. Reinicia el watchdog, mide la distancia y lee la LDR.
2. Evalúa el sabotaje y el fin de intrusión.
3. Atiende el PIN IR y las órdenes RPC, y cierra la cerradura si ha vencido el plazo.
4. Espera un evento de interrupción hasta 200 ms.
5. Publica el estado.

Sin eventos, cada iteración dura unos 200 ms.

| Estado | Valor | Pantalla | Cuándo |
| :--- | :---: | :--- | :--- |
| `SEC_STATE_ARMED_IDLE` | 0 | ARMADO | Reposo con la cerradura cerrada. |
| `SEC_STATE_VERIFYING_PRESENCE` | 1 | VERIFICANDO | Transitorio: se resuelve antes de publicar, así que casi nunca se ve. |
| `SEC_STATE_ACCESS_GRANTED` | 2 | ACCESO | Cerradura abierta durante 5 s. |
| `SEC_STATE_ALARM_INTRUSION` | 3 | ALARMA | Intrusión confirmada. |
| `SEC_STATE_SABOTAGE_ALERT` | 4 | SABOTAJE | LDR tapada. |

### 3.1 Reglas

* **Intrusión:** con la cerradura cerrada y sin alarma activa, un evento del PIR mide la distancia.
  * Si es menor de 100 cm, se pasa a `ALARM_INTRUSION` y se envía una alerta.
  * Si no, se registra como falsa alarma y se vuelve a `ARMED_IDLE`.
* **Fin de intrusión:** en `ALARM_INTRUSION`, si la distancia se mantiene en 100 cm o más durante 2 s seguidos, se vuelve a `ARMED_IDLE` (o a `SABOTAGE_ALERT` si el sabotaje sigue activo). Si la distancia baja de 100 cm antes de tiempo, la cuenta se reinicia.
* **Sabotaje con histéresis:** solo se evalúa con la cerradura cerrada, y las muestras se toman con al menos 150 ms de separación.
  * **Entrada:** 3 muestras seguidas por debajo de 250 mV. Se marca `sabotage_detected`, se emite un pitido y se envía una alerta.
  * **Salida:** 3 muestras seguidas de 400 mV o más. Se desmarca `sabotage_detected` y, si el estado era `SABOTAGE_ALERT`, se vuelve a `ARMED_IDLE`.
  * Una lectura entre 250 y 400 mV no cambia nada e interrumpe la secuencia.
* **La primera alarma manda:** si salta el sabotaje durante una intrusión, se envía su alerta, pero el estado sigue en `ALARM_INTRUSION`.
* **PIR con alarma activa:** en `ALARM_INTRUSION` o `SABOTAGE_ALERT`, el PIR solo escribe un log. Con la cerradura abierta, se ignora.
* **Acceso autorizado:** un PIN correcto o una orden RPC llaman a `grant_access()`, que:
  * resuelve cualquier alarma, pone `sabotage_detected = false` y reinicia los contadores;
  * suma 1 a `access_count` y abre la cerradura 5 s.

  Si al cerrar la LDR sigue tapada, el sabotaje vuelve a activarse y se envía otra alerta.
* **PIN IR:** los dígitos se acumulan hasta 4 y se comparan con `IR_PIN`. Las teclas que no son dígitos se ignoran. Si `IR_PIN` está vacío, la apertura por mando está deshabilitada. Los logs no muestran ni el PIN ni los dígitos.
* **Timbre:** envía una alerta sin cambiar el estado.

### 3.2 Señales

| Evento | Zumbador | LED |
| :--- | :--- | :--- |
| Intrusión confirmada | 3200 Hz, 250 ms | Rojo |
| Sabotaje | 3000 Hz, 150 ms | Sin cambio |
| Acceso autorizado | 2500 Hz, 120 ms | Verde (rojo apagado) |
| PIN incorrecto o no configurado | 800 Hz, 300 ms | Sin cambio |
| Timbre | 1800 Hz, 150 ms | Sin cambio |
| Cierre, fin de alarma | — | Rojo |

Los tonos son pitidos únicos y bloquean la FSM mientras suenan.

### 3.3 Pantalla OLED

Muestra cuatro líneas de texto (estado, distancia en cm, luz en mV e IP) y una barra de proximidad en la fila inferior. La barra crece al acercarse algo a menos de 200 cm y aparece rellena en `ALARM_INTRUSION`. Cada 250 ms solo se redibujan las líneas que han cambiado.

---

## 4. Red

### 4.1 Wi-Fi y modo de configuración (`wifi_manager.c`)

La tarea se conecta en modo STA (seguridad mínima WPA2) con ahorro de energía `WIFI_PS_MIN_MODEM`. Ante cada desconexión, reintenta hasta 5 veces; el contador vuelve a cero al obtener IP.

Si falla de nuevo con los reintentos agotados, pasa a modo AP+STA y deja de intentar la conexión STA hasta el siguiente reinicio:

* **Punto de acceso:** `SafeAccess_Setup_AP`, canal 1, WPA/WPA2, máximo 4 clientes, IP 192.168.4.1.
  * La contraseña es `AP_PASS`.
  * Si falta o tiene menos de 8 caracteres, se genera una aleatoria que no se muestra en ningún sitio, y en la práctica el punto de acceso queda inaccesible.
* **Portal HTTP:**
  * `GET /` sirve `/spiffs/index.html`.
  * `POST /save` registra qué campos llegan (sin sus valores), responde que los datos no se guardan y reinicia al cabo de 1 s. La configuración no cambia.
* **BLE:** se inicia la pila NimBLE con el nombre `SafeAccess-IoT-Prov`, sin anuncio ni servicios.

### 4.2 Telegram (`telegram_cam.c`)

Por cada alerta, y solo si hay conexión STA (si no, se descarta):

1. Reserva un búfer de 32 KB.
2. Descarga `http://<CAM_IP>:8080/shot.jpg` (aplicación IP Webcam en el móvil, timeout de 4 s). Una foto mayor de 32 KB se envía truncada. Si no se recibe nada, no se envía nada a Telegram.
3. Envía la foto a `https://api.telegram.org/bot<TG_BOT_TOKEN>/sendPhoto` en un `multipart/form-data`. El texto es `ALERTA SafeAccess-IoT: <causa> | Distancia: <d> cm | Luz LDR: <v> mV`.
4. Registra el código HTTP de la respuesta, sin reintentar.

Los logs de `esp_http_client` están desactivados, porque imprimirían la URL con el token del bot.

### 4.3 Telemetría y RPC (`mqtt_tb.c`)

Tras la primera conexión STA, el cliente se conecta a `mqtt://eu.thingsboard.cloud:1883` (sin TLS) con `TB_TOKEN` como usuario. Mientras está conectado, publica cada 3 s en `v1/devices/me/telemetry` con QoS 1:

```json
{"distance_cm": 42, "ldr_mv": 1820, "lock_open": false, "sabotage": false, "access_count": 7, "security_state": 0}
```

`distance_cm` es un entero y `security_state` es el valor numérico del estado (tabla del apartado 3).

El dispositivo se suscribe a `v1/devices/me/rpc/request/+`. Los métodos `openDoor` y `setLock` abren la cerradura 5 s, sea cual sea el valor de `params`. No se envía respuesta, así que desde ThingsBoard hay que usar RPC de un solo sentido: una RPC de dos sentidos abre la puerta igualmente, pero acaba en timeout.

---

## 5. Watchdog y OTA

* **Watchdog (TWDT):** 5 s. Vigila la tarea de la FSM y las tareas *idle* de ambos núcleos. Si vence, avisa por el puerto serie, pero no reinicia el microcontrolador (`CONFIG_ESP_TASK_WDT_PANIC` no está activado).
* **OTA:**
  * La tabla de particiones tiene dos ranuras de aplicación de 1472 KB y el rollback está activado.
  * Al arrancar, `ota_manager_verify_boot()` marca como válida una imagen recién actualizada.
  * `vTask_OTA` descargaría el firmware de `OTA_URL` al recibir `OTA_REQUEST_BIT`, pero ninguna parte del código activa ese bit. Por tanto, las actualizaciones OTA no se usan.

---

## 6. Configuración (`spiffs_image/wifi_config.txt`)

El fichero se graba en la partición SPIFFS `storage` junto con `index.html` y se lee al arrancar. Contiene credenciales, así que **no se sube al repositorio** (está en `.gitignore`).

El repositorio incluye en su lugar la plantilla `spiffs_image/wifi_config.example.txt`, con las claves vacías. Antes de compilar hay que copiarla y rellenar los valores:

```bash
cp spiffs_image/wifi_config.example.txt spiffs_image/wifi_config.txt
```

Sin `wifi_config.txt`, el firmware compila y arranca igualmente. Al arrancar, avisa en el log de que no encuentra el fichero y muestra los mensajes `FALTA CONFIGURACION`; no se conecta a la red Wi-Fi y no abre con el mando.

Formato: una clave por línea, `CLAVE=valor`, sin espacios alrededor del `=`. Las claves desconocidas se ignoran y los valores demasiado largos se truncan. Este es el contenido de la plantilla:

```ini
WIFI_SSID=
WIFI_PASS=
AP_PASS=
TB_TOKEN=
TG_BOT_TOKEN=
TG_CHAT_ID=
CAM_IP=
IR_PIN=
OTA_URL=
```

| Clave | Uso | Si falta |
| :--- | :--- | :--- |
| `WIFI_SSID` / `WIFI_PASS` | Red Wi-Fi (máx. 31 / 63 caracteres) | SSID `SafeAccess_Lab`. Sin contraseña no conecta y se avisa en el log. |
| `TB_TOKEN` | Token del dispositivo en ThingsBoard | `TOKEN_PENDIENTE` (ThingsBoard rechaza la conexión) |
| `TG_BOT_TOKEN` / `TG_CHAT_ID` | Bot y chat de Telegram | Vacíos (el envío falla) |
| `CAM_IP` | IP del móvil con IP Webcam | `192.168.1.50` |
| `IR_PIN` | PIN de 4 dígitos | Vacío: apertura por mando deshabilitada, con aviso en el log |
| `AP_PASS` | Contraseña del punto de acceso de configuración (8 a 63 caracteres) | Contraseña aleatoria no mostrada, con aviso en el log |
| `OTA_URL` | URL del firmware para OTA | No se usa hoy |

Los logs no imprimen contraseñas, tokens ni el PIN.

---

## 7. Compilar y flashear

Probado con ESP-IDF v5.3.1. Requiere al menos v5.2, por el driver `driver/i2c_master.h`. Con el entorno de ESP-IDF cargado, desde la raíz del proyecto:

```bash
cp spiffs_image/wifi_config.example.txt spiffs_image/wifi_config.txt   # solo la primera vez; después, rellenar los valores (apartado 6)
idf.py set-target esp32
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

`flash` graba el bootloader, la tabla de particiones, los datos OTA iniciales, la aplicación y la imagen SPIFFS generada a partir de `spiffs_image/`, con lo que sustituye la configuración que hubiera en el equipo. Para salir del monitor se pulsa `Ctrl + ]`.

Tabla de particiones (`partitions.csv`):

| Nombre | Tipo | Offset | Tamaño |
| :--- | :--- | :--- | :--- |
| `nvs` | data, nvs | 0x9000 | 24 KB |
| `phy_init` | data, phy | 0xF000 | 4 KB |
| `otadata` | data, ota | 0x10000 | 8 KB |
| `ota_0` | app | 0x20000 | 1472 KB |
| `ota_1` | app | 0x190000 | 1472 KB |
| `storage` | data, spiffs | 0x300000 | 1024 KB |

Estructura del código: `main/include` (cabeceras, `pinout.h` y `app_types.h`) y `main/src`, con un fichero por módulo: `hal_sensors`, `hal_actuators`, `oled_ui`, `security_fsm`, `wifi_manager`, `mqtt_tb`, `telegram_cam`, `ota_manager` y `main`.

---

## 8. Prueba en banco

Al arrancar, el monitor serie debe mostrar estos mensajes, por este orden e intercalados con los de ESP-IDF:

```text
I SAFEACCESS_MAIN: Iniciando SafeAccess-IoT
I HAL_ACTUATORS: Actuadores inicializados (Rele GPIO2, Buzzer PWM GPIO18, LEDs GPIO25/26)
I HAL_SENSORS: Sensores inicializados correctamente (ADC1, PIR, HC-SR04, IR RMT)
I OLED_UI: OLED inicializada en 0x3C
I WIFI_MGR: Configuracion SPIFFS cargada: SSID='<ssid>', CAM_IP='<ip>'
I SAFEACCESS_MAIN: Arranque completado. Heap interno libre: <n> bytes
I WIFI_MGR: Politica de bajo consumo WIFI_PS_MIN_MODEM activada
I WIFI_MGR: Conectado en modo STA. IP asignada: <ip>
I MQTT_TB: Conectado a ThingsBoard Cloud y suscrito a canal RPC
```

Si falta configuración, aparecen además los avisos `FALTA CONFIGURACION` o `AP_PASS ausente`. Sin pantalla, aparece `OLED no detectada en 0x3C; se continua sin pantalla`.

| Prueba | Cómo | Resultado esperado |
| :--- | :--- | :--- |
| Reposo | Arrancar sin nada delante | ARMADO, LED rojo, distancia y luz cambiando en la OLED |
| Falsa alarma | Activar el PIR con el sensor despejado | Log de falsa alarma, sigue ARMADO |
| Intrusión | Activar el PIR con la mano a menos de 100 cm | ALARMA, pitido de 3200 Hz, foto en Telegram |
| Fin de intrusión | Retirar la mano más de 100 cm durante 2 s | ARMADO |
| Sabotaje | Tapar la LDR hasta bajar de 250 mV | SABOTAJE en menos de 1 s, pitido de 3000 Hz, foto en Telegram |
| Fin de sabotaje | Destapar la LDR (400 mV o más) | ARMADO |
| PIN correcto | Teclear `IR_PIN` en el mando | ACCESO, LED verde y relé activado durante 5 s, luego ARMADO |
| PIN incorrecto | Teclear 4 dígitos distintos | Pitido de 800 Hz, sin cambio de estado |
| Apertura remota | RPC de un solo sentido `openDoor` desde ThingsBoard | Igual que el PIN correcto |
| Acceso durante alarma | PIN correcto en ALARMA o SABOTAJE | Se resuelve la alarma y se abre 5 s |
| Timbre | Pulsar el botón | Pitido de 1800 Hz y foto en Telegram |
| Telemetría | Revisar la última telemetría en ThingsBoard | Valores nuevos cada 3 s |

La prueba del relé con el solenoide sigue el orden del apartado 1.1.

---

## 9. Mejoras futuras

No implementado en el firmware actual:

* **Actualización OTA:** activar `OTA_REQUEST_BIT`, por ejemplo al detectar una nueva versión en los atributos compartidos de ThingsBoard.
* **Configuración desde el portal web:** guardar en `/spiffs/wifi_config.txt` los datos enviados a `POST /save` antes de reiniciar.
* **Configuración por BLE:** publicar un servicio GATT con características de escritura para los mismos parámetros.
* **Respuesta RPC:** contestar en `v1/devices/me/rpc/response/<id>` y respetar `params` en `setLock`.
* **Fecha y hora** en el texto de las alertas de Telegram.

Diagramas de `docs/img` que no coinciden con el código y hay que regenerar antes de volver a incluirlos:

* `fsm_seguridad.png`: tono y LED continuos, y faltan las reglas del apartado 3.1.
* `fsm_red_failover.png`: reintentos con espera y guardado de la configuración por web o BLE.
* `concurrencia_dualcore.png`: sitúa las interrupciones en Core 1 y muestra a la FSM esperando bits del grupo de eventos, cuando solo los lee y borra. También presenta la OTA como activa.
