# SafeAccess-IoT

**Control de acceso y detección de intrusión con verificación por foto, sobre ESP32 y FreeRTOS.**

![Plataforma](https://img.shields.io/badge/SoC-ESP32--WROOM--32-E7352C)
![Framework](https://img.shields.io/badge/ESP--IDF-v5.3.1-E7352C)
![RTOS](https://img.shields.io/badge/RTOS-FreeRTOS%20dual--core-2E7D32)
![Lenguaje](https://img.shields.io/badge/C-GNU17-00599C)
![Versión](https://img.shields.io/badge/versión-1.1-555555)

| | |
| :--- | :--- |
| **Asignatura** | Sistemas Basados en Computador (SBC), ETSISI, Universidad Politécnica de Madrid |
| **Grupo** | SBC26T06: Ana Cuevas, Cristian Saiz |
| **Plataforma** | ESP32-WROOM-32, dos núcleos, 4 MB de flash |
| **Entorno** | ESP-IDF v5 (compilado con v5.3.1; requiere v5.2 o posterior) |

SafeAccess-IoT controla la cerradura de una puerta y vigila su entorno. Cuando el sensor de movimiento se activa, un sensor de distancia comprueba si hay alguien a menos de 100 cm antes de dar la alarma. Si lo hay, el equipo toma una foto con un móvil reutilizado y la envía a Telegram.

La puerta se abre durante 5 s de tres formas: con un PIN desde un mando infrarrojo, con `/abrir` desde Telegram o con una orden RPC desde ThingsBoard. El estado se ve en una pantalla OLED local y en ThingsBoard.

**Contenido:** [1. Problema y solución](#1-problema-solución-y-propuesta-de-valor) · [2. Hardware](#2-arquitectura-hardware-y-mapa-de-pines) · [3. Firmware](#3-arquitectura-de-firmware) · [4. Funcionalidades](#4-funcionalidades-y-conectividad) · [5. Particiones y repositorio](#5-particiones-y-estructura-del-repositorio) · [6. Puesta en marcha](#6-configuración-compilación-y-flasheo) · [7. Imágenes](#7-imágenes-del-sistema) · [8. Limitaciones](#8-limitaciones-conocidas-y-trabajo-futuro)

---

## 1. Problema, solución y propuesta de valor

Un detector PIR aislado reacciona a cualquier cambio de infrarrojos: corrientes de aire caliente, mascotas o gente que pasa lejos. Las falsas alarmas repetidas acaban haciendo que el usuario ignore los avisos. Añadir vídeo para comprobarlos suele exigir una cámara dedicada o una cuota mensual.

| Necesidad | Solución en SafeAccess-IoT |
| :--- | :--- |
| Reducir falsas alarmas | El PIR solo inicia la comprobación. La intrusión exige además una distancia menor de 100 cm en el HC-SR04. |
| Detectar manipulación | Una LDR vigila si tapan el equipo, usando un margen de seguridad y tres muestras seguidas para no reaccionar a una sombra. |
| Ver qué ocurre | Un móvil en desuso con la aplicación *IP Webcam* hace de cámara, sin coste adicional de hardware. |
| Actuar a distancia | Bot de Telegram con comandos y RPC de ThingsBoard. |
| No depender de la red | Sensores, alarma local y apertura por PIN siguen funcionando sin Wi-Fi. |

**Objetivos de Desarrollo Sostenible (Agenda 2030 de la ONU):**

* **ODS 9 (Industria, innovación e infraestructura):** nodo IoT de bajo coste con protocolos abiertos (MQTT, HTTP).
* **ODS 11 (Ciudades y comunidades sostenibles):** seguridad de accesos asequible para viviendas y espacios comunes.
* **ODS 12 (Producción y consumo responsables):** segunda vida para un móvil en desuso.

---

## 2. Arquitectura hardware y mapa de pines

<p align="center">
  <img src="docs/img/diagrama_fisico.png" alt="Diagrama de bloques de SafeAccess-IoT" width="850">
</p>
<p align="center"><em>Figura 1. Sensores, actuadores y servicios conectados al ESP32. El enlace con Telegram lleva alertas y también comandos.</em></p>

### 2.1 Mapa de pines (`main/include/pinout.h`)

| GPIO | Macro | Elemento | Periférico | Configuración |
| :---: | :--- | :--- | :--- | :--- |
| 34 | `PIN_LDR_ADC_CHAN` | LDR | ADC1, canal 6 | Atenuación de 12 dB, lectura calibrada en mV |
| 13 | `PIN_PIR_SENSOR` | Sensor PIR | ISR de GPIO | Flanco de subida, pull-down interna |
| 17 | `PIN_HC_TRIG` | HC-SR04, disparo | GPIO (salida) | Pulso de 10 µs |
| 16 | `PIN_HC_ECHO` | HC-SR04, eco | GPIO (entrada) | Pull-down interna, medida con `esp_timer` |
| 4 | `PIN_IR_RECEIVER` | Receptor infrarrojo | RMT RX | Resolución de 1 µs, trama NEC decodificada por software |
| 19 | `PIN_DOORBELL_BTN` | Pulsador del timbre | ISR de GPIO | Flanco de bajada, pull-up interna |
| 21 | `PIN_I2C_SDA` | OLED, datos | I2C0 | 400 kHz, dirección 0x3C, pull-up interna |
| 22 | `PIN_I2C_SCL` | OLED, reloj | I2C0 | Igual que SDA |
| 2 | `PIN_RELAY_LOCK` | Relé de la cerradura | GPIO (salida) | Nivel alto = cerradura abierta |
| 18 | `PIN_BUZZER_PWM` | Zumbador pasivo | LEDC, canal 0 | PWM de 10 bits, ciclo de trabajo del 50 % |
| 25 | `PIN_LED_RED` | LED rojo | GPIO (salida) | Armado o alarma |
| 26 | `PIN_LED_GREEN` | LED verde | GPIO (salida) | Acceso concedido |

La LDR usa el ADC1 porque el ADC2 no se puede leer con el Wi-Fi activo. También se evitan los GPIO 6 a 11, reservados para la memoria flash.

### 2.2 Acondicionamiento y protección

Estos componentes pertenecen al montaje; el código no puede comprobar sus valores.

| Elemento | Componente | Motivo |
| :--- | :--- | :--- |
| Eco del HC-SR04 | Divisor de 1 kΩ (serie) y 2,2 kΩ (a GND) | El eco es de 5 V y las entradas del ESP32 son de 3,3 V. Resultado: 5 × 2,2 / 3,2 ≈ 3,44 V. |
| LDR | LDR a 3,3 V y 10 kΩ a GND | Forma un divisor: a menos luz, menos tensión en GPIO 34. |
| LED rojo y verde | 330 Ω en serie con cada uno | Limita la corriente del GPIO. |
| Solenoide de 12 V | Diodo *flyback* 1N4007 en antiparalelo, cátodo a +12 V | Absorbe el pico de tensión al cortar la corriente de la bobina. |
| Alimentación | GND común entre el ESP32 y la fuente de 12 V | Referencia única de tensión en todo el montaje. |

El solenoide se alimenta desde su propia fuente de 12 V a través del contacto normalmente abierto (NO) del relé. Nunca se conecta directamente al ESP32.

**Precauciones con el relé:**

* El firmware supone un módulo **activo a nivel alto**. Con uno activo a nivel bajo, la cerradura quedaría abierta en reposo.
* GPIO 2 es un pin de arranque (*strapping*). Si el módulo lo mantiene a nivel alto durante el reset, el flasheo puede fallar.

---

## 3. Arquitectura de firmware

Las tareas propias se fijan a un núcleo con `xTaskCreatePinnedToCore()`. Core 1 atiende la seguridad y la pantalla; Core 0, la red. Así, una negociación TLS o una espera de red no detiene la máquina de estados.

```mermaid
flowchart LR
    subgraph C0["Core 0: red, TLS, MQTT y OTA"]
        ISR["ISR de PIR y timbre"]
        WIFI["vTask_WiFi_Mgr"]
        MQTT["vTask_MQTT_TB"]
        TG["vTask_Telegram_Cam"]
        OTA["vTask_OTA"]
    end

    subgraph IPC["Comunicación entre tareas"]
        QG[("q_gpio_events")]
        QT[("q_telemetry_ui")]
        QA[("q_telegram_alerts")]
        EG{{"eg_system_events"}}
    end

    subgraph C1["Core 1: seguridad e interfaz local"]
        FSM["vTask_Security_FSM<br/>sensores, cerradura y TWDT"]
        OLED["vTask_OLED_UI"]
    end

    ISR --> QG --> FSM
    FSM --> QT
    QT --> OLED
    QT --> MQTT
    QT --> TG
    FSM --> QA --> TG
    TG -- "/foto" --> QA
    WIFI <-- "estado de red" --> EG
    MQTT -- "RPC_OPEN_DOOR_BIT" --> EG
    TG -- "RPC_OPEN_DOOR_BIT" --> EG
    EG --> FSM
    EG -. "OTA_REQUEST_BIT, sin uso" .-> OTA
```

### 3.1 Tareas (`main/src/main.c`)

| Tarea | Núcleo | Prioridad | Pila | IPC | Responsabilidad |
| :--- | :---: | :---: | :---: | :--- | :--- |
| `vTask_Security_FSM` | 1 | 10 | 4096 B | Recibe `q_gpio_events`; escribe `q_telemetry_ui` y `q_telegram_alerts`; consume `RPC_OPEN_DOOR_BIT` | Sensores, estados, PIN, cerradura y watchdog |
| `vTask_OLED_UI` | 1 | 3 | 3072 B | Lee `q_telemetry_ui` | Refresco de la pantalla cada 250 ms |
| `vTask_WiFi_Mgr` | 0 | 6 | 4096 B | Espera `WIFI_FAILOVER_AP_BIT` | Conexión STA y modo de configuración |
| `vTask_MQTT_TB` | 0 | 5 | 4096 B | Espera `WIFI_CONNECTED_BIT`; lee `q_telemetry_ui` | Telemetría de ThingsBoard cada 3 s |
| `vTask_Telegram_Cam` | 0 | 5 | 8192 B | Recibe `q_telegram_alerts`; lee `q_telemetry_ui`; activa `RPC_OPEN_DOOR_BIT` | Fotos, alertas y comandos del bot |
| `vTask_OTA` | 0 | 4 | 8192 B | Espera `OTA_REQUEST_BIT` | Descarga de firmware (hoy sin activar) |

`app_main` se ejecuta en Core 0 e instala allí las interrupciones de GPIO, RMT e I2C. Las tareas internas de ESP-IDF, como el cliente MQTT o el servidor HTTP, no las fija este proyecto a ningún núcleo.

### 3.2 Comunicación entre tareas (`main/include/app_types.h`)

| Recurso | Tipo | Uso |
| :--- | :--- | :--- |
| `q_gpio_events` | Cola de 10 `gpio_intr_event_t` | La ISR envía los eventos del PIR y del timbre con `xQueueSendFromISR()`. |
| `q_telemetry_ui` | Cola de 1 `telemetry_msg_t` | Último estado: la FSM lo sobrescribe con `xQueueOverwrite()` y los demás lo leen con `xQueuePeek()`, sin vaciarla. |
| `q_telegram_alerts` | Cola de 4 `intrusion_alert_t` | Peticiones de foto. Si está llena, la nueva se descarta para no bloquear la FSM. |
| `eg_system_events` | `EventGroup` | Señales entre módulos (tabla siguiente). |

| Bit | Macro | Significado |
| :---: | :--- | :--- |
| 0 | `WIFI_CONNECTED_BIT` | Hay IP en modo STA. |
| 1 | `WIFI_FAILOVER_AP_BIT` | Reintentos agotados: activar el modo de configuración. |
| 2 | `RPC_OPEN_DOOR_BIT` | Apertura remota, desde ThingsBoard o Telegram. |
| 3 | `OTA_REQUEST_BIT` | Reservado. Ninguna tarea lo activa todavía. |

<p align="center">
  <img src="docs/img/concurrencia_dualcore.png" alt="Arquitectura Dual-Core y Sincronización IPC de SafeAccess-IoT" width="900">
</p>
<p align="center"><em>Figura 2. Diagrama de diseño de la concurrencia. Tareas, prioridades, pilas y colas coinciden con el código; las diferencias se detallan en el apartado 7.</em></p>

---

## 4. Funcionalidades y conectividad

### 4.1 Máquina de estados y filtro multicapa (`security_fsm.c`)

| Valor | Estado | Pantalla | Significado |
| :---: | :--- | :--- | :--- |
| 0 | `SEC_STATE_ARMED_IDLE` | ARMADO | Vigilancia con la cerradura cerrada |
| 1 | `SEC_STATE_VERIFYING_PRESENCE` | VERIFICANDO | Paso transitorio mientras se mide la distancia; no llega a publicarse |
| 2 | `SEC_STATE_ACCESS_GRANTED` | ACCESO | Cerradura abierta durante 5 s |
| 3 | `SEC_STATE_ALARM_INTRUSION` | ALARMA | Intrusión confirmada |
| 4 | `SEC_STATE_SABOTAGE_ALERT` | SABOTAJE | LDR tapada |

```mermaid
stateDiagram-v2
    state "ARMED_IDLE" as A
    state "VERIFYING_PRESENCE" as V
    state "ALARM_INTRUSION" as I
    state "SABOTAGE_ALERT" as S
    state "ACCESS_GRANTED" as G

    [*] --> A
    A --> V: evento PIR
    V --> I: menos de 100 cm
    V --> A: 100 cm o más
    I --> A: 2 s despejado
    I --> S: 2 s despejado y LDR tapada
    A --> S: 3 muestras bajo 250 mV
    S --> A: 3 muestras de 400 mV o más
    A --> G: PIN, /abrir o RPC
    I --> G: PIN, /abrir o RPC
    S --> G: PIN, /abrir o RPC
    G --> A: 5 s
```

**Reglas de cada capa:**

* **PIR y HC-SR04:** el PIR genera una interrupción y la FSM mide la distancia. Por debajo de 100 cm hay intrusión; si no, se registra una falsa alarma. El PIR se ignora con la cerradura abierta y no genera alertas nuevas si ya hay una alarma activa.
* **Fin de intrusión:** la zona debe seguir despejada (100 cm o más) durante 2 s seguidos.
* **LDR:** el sabotaje se activa con 3 muestras seguidas por debajo de 250 mV y termina con 3 de 400 mV o más. Las muestras se separan al menos 150 ms. No se evalúa con la cerradura abierta.
* **Intrusión y sabotaje a la vez:** se envían ambas alertas, pero el estado sigue en `ALARM_INTRUSION`.
* **PIN infrarrojo:** se comparan 4 dígitos con `IR_PIN`. Si `IR_PIN` está vacío, la apertura por mando queda deshabilitada. Los códigos de las teclas son los del mando NEC del kit de laboratorio.
* **Timbre:** pide una foto y emite un pitido sin cambiar de estado.
* **Acceso autorizado:** resuelve cualquier alarma, suma 1 a `access_count` y abre la cerradura 5 s.

Sin eventos, el bucle se repite cada 200 ms aproximadamente, por lo que el cierre puede retrasarse ese tiempo.

| Evento | Zumbador | LED |
| :--- | :--- | :--- |
| Intrusión confirmada | 3200 Hz, 250 ms | Rojo |
| Sabotaje | 3000 Hz, 150 ms | Sin cambio |
| Acceso autorizado | 2500 Hz, 120 ms | Verde |
| PIN incorrecto o sin configurar | 800 Hz, 300 ms | Sin cambio |
| Timbre | 1800 Hz, 150 ms | Sin cambio |
| Cierre o fin de alarma | Sin sonido | Rojo |

<p align="center">
  <img src="docs/img/fsm_seguridad.png" alt="Máquina de Estados Finita FSM de Seguridad Multicapa" width="850">
</p>
<p align="center"><em>Figura 3. Diagrama de diseño de la FSM. Las condiciones de salida de las alarmas son las del diagrama anterior; véase el apartado 7.</em></p>

### 4.2 Pantalla OLED (`oled_ui.c`)

Muestra el estado, la distancia, la luz en mV, la IP y una barra de proximidad que crece por debajo de 200 cm. Solo se redibujan las líneas que cambian. Si la pantalla no responde al arrancar, el resto del sistema funciona igual.

El código está ajustado para un controlador SH1106. Con un SSD1306 hay que cambiar `OLED_COL_OFFSET` de 2 a 0.

### 4.3 Bot de Telegram bidireccional (`telegram_cam.c`)

**Alertas con foto.** Se envían ante una intrusión, un sabotaje o una pulsación del timbre:

1. La FSM deja la alerta en `q_telegram_alerts` y sigue trabajando.
2. La tarea de Telegram reserva 32 KB de RAM y descarga `http://<CAM_IP>:8080/shot.jpg`.
3. Envía la foto por HTTPS con `sendPhoto`, junto con la causa, la distancia y la luz medidas.
4. Si el envío falla, lo repite una vez. Después libera la memoria.

La foto nunca se escribe en la flash. Si la cámara no responde, no se envía ningún aviso; si no hay Wi-Fi, la alerta se descarta.

**Comandos.** Cuando no hay alertas pendientes, el equipo consulta `getUpdates` cada 4 s aproximadamente:

| Comando | Acción | Respuesta |
| :--- | :--- | :--- |
| `/estado` | Lee el último estado publicado | Estado, distancia, luz, puerta y número de accesos |
| `/foto` | Encola una captura | Foto con los datos actuales |
| `/abrir` | Activa `RPC_OPEN_DOOR_BIT` | Confirmación de apertura durante 5 s |

**Seguridad del bot:**

* Solo se atienden los mensajes cuyo `chat.id` coincide con `TG_CHAT_ID`. El resto se ignora y queda registrado en el log. Si se configura un grupo, cualquiera de sus miembros puede abrir.
* Tras arrancar, el primer sondeo descarta el último mensaje pendiente. Así, un `/abrir` antiguo no abre la puerta después de un reinicio.
* Los certificados del servidor se validan con el almacén de certificados raíz de ESP-IDF.
* Los logs de `esp_http_client` están desactivados porque la URL contiene el token.

El ahorro de energía del Wi-Fi se desactiva durante cada operación con Telegram y se recupera al terminar.

### 4.4 ThingsBoard (`mqtt_tb.c`)

El cliente se conecta a `mqtt://eu.thingsboard.cloud:1883` con `TB_TOKEN` como usuario. Cada 3 s publica en `v1/devices/me/telemetry` con QoS 1:

```json
{"distance_cm": 42, "ldr_mv": 1820, "lock_open": false, "sabotage": false, "access_count": 7, "security_state": 0}
```

`security_state` es el valor numérico de la tabla del apartado 4.1.

Para la apertura remota se suscribe a `v1/devices/me/rpc/request/+`. Tanto `openDoor` como `setLock` abren la puerta 5 s e ignoran `params`. El equipo no responde a la petición, así que el widget debe usar **RPC de un solo sentido** (*one-way*).

### 4.5 Wi-Fi, *failover* y provisión (`wifi_manager.c`)

1. **Arranque:** monta SPIFFS y lee `/spiffs/wifi_config.txt`.
2. **Modo STA:** se conecta con WPA2 como mínimo y ahorro de energía *Modem-Sleep* (`WIFI_PS_MIN_MODEM`).
3. **Reintentos:** hasta 5 seguidos. El contador vuelve a cero al obtener IP.
4. **Failover:** si se agotan, pasa a modo AP+STA y activa el modo de configuración. No vuelve a intentar la conexión STA hasta el siguiente reinicio.

| Canal de provisión | Estado actual |
| :--- | :--- |
| **SPIFFS** (`wifi_config.txt`) | **Operativo.** Es la única forma de cambiar la configuración, y requiere volver a flashear. |
| **SoftAP** `SafeAccess_Setup_AP` en `192.168.4.1` | **Parcial.** La red y el formulario web funcionan, pero `POST /save` no guarda los datos: solo reinicia el equipo. |
| **BLE** (NimBLE, `SafeAccess-IoT-Prov`) | **Preparado.** Arranca la pila y fija el nombre, pero no se anuncia ni ofrece un servicio GATT de provisión. |

El SoftAP usa el canal 1, WPA/WPA2 y admite 4 clientes. Su contraseña es `AP_PASS`. Si falta o tiene menos de 8 caracteres, se genera una aleatoria que no se muestra, de modo que la red queda cerrada y no abierta.

<p align="center">
  <img src="docs/img/fsm_red_failover.png" alt="Máquina de Estados de Conectividad y Provisión Dual Failover" width="850">
</p>
<p align="center"><em>Figura 4. Diseño previsto de la conectividad. El guardado desde la web y la provisión BLE aún no están implementados; véase el apartado 7.</em></p>

### 4.6 Dual-OTA y watchdog

**Dual-OTA (`ota_manager.c`).** La flash reserva dos ranuras de aplicación, `ota_0` y `ota_1`, para que una actualización no sobrescriba la imagen en uso.

* **Rollback:** está activado. Tras una actualización, la imagen nueva solo se marca como válida si se completa la inicialización de los módulos. Si el equipo se reinicia antes, el bootloader vuelve a la anterior.
* **Descarga:** `vTask_OTA` usa `esp_https_ota()` con la URL de `OTA_URL`.
* **Estado actual:** la infraestructura está completa, pero ningún módulo activa `OTA_REQUEST_BIT`. Por tanto, hoy no se puede lanzar una actualización remota.

**Watchdog (TWDT).** Con un plazo de 5 s, vigila `vTask_Security_FSM` y las tareas *idle* de ambos núcleos. Si vence, avisa por el puerto serie, pero no reinicia el equipo porque `CONFIG_ESP_TASK_WDT_PANIC` no está activado.

---

## 5. Particiones y estructura del repositorio

### 5.1 Mapa de particiones (`partitions.csv`)

| Nombre | Tipo | Offset | Tamaño | Contenido |
| :--- | :--- | :--- | ---: | :--- |
| `nvs` | data, nvs | `0x9000` | 24 KB | Datos internos del Wi-Fi |
| `phy_init` | data, phy | `0xF000` | 4 KB | Inicialización de la radio |
| `otadata` | data, ota | `0x10000` | 8 KB | Ranura de arranque activa |
| `ota_0` | app | `0x20000` | 1472 KB | Aplicación, ranura A |
| `ota_1` | app | `0x190000` | 1472 KB | Aplicación, ranura B |
| `storage` | data, spiffs | `0x300000` | 1024 KB | `index.html` y `wifi_config.txt` |

La tabla ocupa los 4 MB de la flash.

### 5.2 Estructura del repositorio

```text
SafeAccess-IoT/
├── CMakeLists.txt                  Proyecto ESP-IDF
├── partitions.csv                  Tabla de particiones
├── sdkconfig.defaults              Opciones de ESP-IDF del proyecto
├── README.md
├── docs/img/
│   ├── concurrencia_dualcore.png
│   ├── diagrama_fisico.png
│   ├── fsm_red_failover.png
│   └── fsm_seguridad.png
├── main/
│   ├── CMakeLists.txt              Fuentes, dependencias e imagen SPIFFS
│   ├── include/
│   │   ├── app_types.h             Tipos, colas y bits compartidos
│   │   ├── pinout.h                Asignación de pines
│   │   └── ...                     Una cabecera por módulo
│   └── src/
│       ├── main.c                  Inicialización y creación de tareas
│       ├── security_fsm.c          Máquina de estados
│       ├── hal_sensors.c           LDR, PIR, HC-SR04, timbre e infrarrojos
│       ├── hal_actuators.c         Relé, LED y zumbador
│       ├── oled_ui.c               Pantalla OLED
│       ├── wifi_manager.c          Wi-Fi, SPIFFS, portal web y BLE
│       ├── telegram_cam.c          Fotos, alertas y comandos
│       ├── mqtt_tb.c               ThingsBoard
│       └── ota_manager.c           OTA y validación de arranque
└── spiffs_image/
    ├── index.html                  Formulario del portal
    └── wifi_config.example.txt     Plantilla de configuración
```

`wifi_config.txt`, `sdkconfig` y `build/` son locales y están excluidos en `.gitignore`.

---

## 6. Configuración, compilación y flasheo

### 6.1 Preparar los servicios

**Cámara (*IP Webcam*, Android)**

1. Instalar *IP Webcam* y conectar el móvil a la misma red que el ESP32.
2. Elegir una resolución y calidad bajas: la foto debe ocupar menos de **32 KB** o llegará cortada.
3. Mantener el puerto 8080 y no activar usuario ni contraseña, porque el firmware no los envía.
4. Iniciar el servidor y abrir `http://<IP_DEL_MÓVIL>:8080/shot.jpg` en un navegador para comprobarlo.
5. Reservar esa IP en el router, si es posible, y anotarla para `CAM_IP`.

**Bot de Telegram**

1. Abrir un chat con `@BotFather`, enviar `/newbot` y guardar el token para `TG_BOT_TOKEN`.
2. Enviar un mensaje al bot nuevo, con el ESP32 apagado.
3. Abrir `https://api.telegram.org/bot<TOKEN>/getUpdates` y copiar el valor de `chat.id` para `TG_CHAT_ID`.
4. Opcional: enviar `/setcommands` a `@BotFather` para que Telegram sugiera los comandos:

```text
estado - Ver el estado del sistema
foto - Pedir una foto
abrir - Abrir la puerta 5 segundos
```

**ThingsBoard:** crear un dispositivo en `eu.thingsboard.cloud` y copiar su *access token* para `TB_TOKEN`.

### 6.2 Crear `wifi_config.txt`

```bash
cp spiffs_image/wifi_config.example.txt spiffs_image/wifi_config.txt
```

> **Importante:** las credenciales se escriben solo en `wifi_config.txt`, nunca en la plantilla. Ese fichero está en `.gitignore` y no debe subirse a GitHub. Si alguna credencial llega a publicarse, hay que cambiarla: borrar el fichero no la elimina del historial.

Cada línea tiene el formato `CLAVE=valor`, sin espacios alrededor del `=`.

| Clave | Uso | Si falta o se elimina la línea |
| :--- | :--- | :--- |
| `WIFI_SSID` | Nombre de la red (máx. 31 caracteres) | `SafeAccess_Lab` |
| `WIFI_PASS` | Contraseña de la red (máx. 63) | No conecta; aviso en el log |
| `AP_PASS` | Contraseña del SoftAP (8 a 63) | Aleatoria y no mostrada |
| `TB_TOKEN` | Token de ThingsBoard | `TOKEN_PENDIENTE`, que no es válido |
| `TG_BOT_TOKEN` | Token del bot | Telegram no funciona |
| `TG_CHAT_ID` | Chat autorizado | Telegram no funciona |
| `CAM_IP` | IP del móvil | IP de laboratorio fijada en el código; conviene indicarla siempre |
| `IR_PIN` | PIN de 4 dígitos | Apertura por mando deshabilitada |
| `OTA_URL` | URL HTTPS del firmware | Sin efecto hoy |

Una clave presente pero vacía (`CLAVE=`) sustituye al valor por defecto y lo deja vacío.

### 6.3 Compilar y flashear

Con el entorno de ESP-IDF cargado, desde la raíz del repositorio:

```bash
idf.py set-target esp32        # solo la primera vez
idf.py build flash monitor     # añadir -p /dev/ttyUSB0 si no detecta el puerto
```

El flasheo graba también la partición SPIFFS con el contenido de `spiffs_image/`, así que tras cambiar `wifi_config.txt` basta con repetirlo. Se sale del monitor con `Ctrl + ]`.

### 6.4 Comprobar el funcionamiento

Un arranque correcto muestra, entre otros, estos mensajes:

```text
SAFEACCESS_MAIN: Iniciando SafeAccess-IoT
OLED_UI: OLED inicializada en 0x3C
SAFEACCESS_MAIN: Arranque completado. Heap interno libre: <n> bytes
WIFI_MGR: Conectado en modo STA. IP asignada: <ip>
MQTT_TB: Conectado a ThingsBoard Cloud y suscrito a canal RPC
```

| Prueba | Acción | Resultado esperado |
| :--- | :--- | :--- |
| Falsa alarma | Activar el PIR sin nada a menos de 100 cm | Sigue en ARMADO; aviso en el log |
| Intrusión | Activar el PIR con la mano a menos de 100 cm | ALARMA, pitido y foto en Telegram |
| Fin de intrusión | Despejar la zona durante 2 s | ARMADO |
| Sabotaje | Tapar la LDR | SABOTAJE, pitido y foto en Telegram |
| PIN correcto | Teclear `IR_PIN` | ACCESO, LED verde y relé activo 5 s |
| PIN incorrecto | Teclear otros 4 dígitos | Pitido grave, sin abrir |
| Timbre | Pulsar el botón | Pitido y foto en Telegram |
| Comandos | Enviar `/estado`, `/foto` y `/abrir` | Respuestas del apartado 4.3 |
| Chat no autorizado | Enviar `/abrir` desde otro chat | No abre; aviso en el log |
| RPC | Enviar `openDoor` desde ThingsBoard | Igual que el PIN correcto |

---

## 7. Imágenes del sistema

Todas las imágenes de `docs/img/` están integradas en su sección. Las figuras 2, 3 y 4 son diagramas de diseño y difieren en algunos puntos de la versión actual. En esos casos **prevalecen el código y el texto de este documento**.

| Figura | Fichero | Sección | Diferencias con el código |
| :---: | :--- | :--- | :--- |
| 1 | `docs/img/diagrama_fisico.png` | [2](#2-arquitectura-hardware-y-mapa-de-pines) | Ninguna relevante |
| 2 | `docs/img/concurrencia_dualcore.png` | [3.2](#32-comunicación-entre-tareas-mainincludeapp_typesh) | Las ISR se atienden en Core 0, no en Core 1. La FSM consulta los bits sin esperar. Falta la apertura desde Telegram y la OTA no se activa. |
| 3 | `docs/img/fsm_seguridad.png` | [4.1](#41-máquina-de-estados-y-filtro-multicapa-security_fsmc) | Los tonos son pitidos únicos y el LED rojo no parpadea. Faltan la histéresis, los 2 s de zona despejada y la apertura durante una alarma. |
| 4 | `docs/img/fsm_red_failover.png` | [4.5](#45-wi-fi-failover-y-provisión-wifi_managerc) | Los reintentos son inmediatos, sin *backoff*. La web no guarda la configuración y BLE no ofrece GATT. |

---

## 8. Limitaciones conocidas y trabajo futuro

| Limitación actual | Mejora propuesta |
| :--- | :--- |
| El portal web no guarda la configuración | Escribir `wifi_config.txt` en `POST /save` antes de reiniciar |
| BLE no ofrece provisión | Añadir anuncio y un servicio GATT con emparejamiento seguro |
| La OTA no tiene disparador | Activar `OTA_REQUEST_BIT` desde un RPC o atributo de ThingsBoard |
| Tras el *failover* no se recupera la red sola | Reintentar la conexión STA periódicamente |
| MQTT viaja sin cifrar | Usar `mqtts://` en el puerto 8883 |
| Las credenciales se guardan en claro en SPIFFS | Activar el cifrado de flash |
| No hay límite de intentos de PIN | Bloquear temporalmente tras varios fallos |
| Sin cámara no llega ninguna alerta | Enviar un mensaje de texto si falla la captura |
| Un mensaje al bot cuya respuesta supere 1 KB no se puede interpretar y bloquea los comandos siguientes | Ampliar el búfer y avanzar `update_id` aunque falle el análisis |
| El RPC no responde e ignora `params` | Contestar en `v1/devices/me/rpc/response/<id>` |
