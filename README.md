# SafeAccess-IoT — Sistema Embebido de Control de Accesos y Detección de Intrusión con Videoverificación Móvil y Provisión Dual

## 1. Cabecera y Contexto Académico

* **Proyecto:** SafeAccess-IoT
* **Asignatura:** Sistemas Basados en Computador (SBC)
* **Titulación:** Grado en Ingeniería de Computadores / Grado en Ingeniería Informática
* **Centro:** Escuela Técnica Superior de Ingeniería de Sistemas Informáticos (ETSISI), Universidad Politécnica de Madrid (UPM)
* **Grupo de Trabajo:** SBC26T06
    * Ana Cuevas
    * Cristian Saiz
* **Plataforma Hardware:** SoC ESP32-WROOM-32 (Dual-Core Tensilica Xtensa 32-bit LX6, 4 MB SPI Flash)
* **Entorno de Desarrollo:** ESP-IDF v5.x (GNU17 C nativo) sobre FreeRTOS (SMP, 1000 Hz)

SafeAccess-IoT es un nodo empotrado de control de accesos perimetral y seguridad física diseñado sobre el microcontrolador ESP32-WROOM-32. El sistema resuelve las deficiencias habituales de las alarmas convencionales —específicamente la saturación por falsas alarmas debidas a corrientes de convección térmica o animales domésticos— mediante una arquitectura de validación física multicapa ejecutada en tiempo real estricto: detección volumétrica por infrarrojos pasivos (PIR), verificación de proximidad por tiempo de vuelo ultrasónico (<100 cm), monitorización de sabotaje lumínico perimetral por fotorresistencia calibrada y autenticación local por demodulación de código PIN infrarrojo.

Para solventar el elevado coste y la dependencia de plataformas propietarias en la videoverificación remota, SafeAccess-IoT elimina la necesidad de módulos de cámara dedicados con memoria PSRAM externa (tipo ESP32-CAM). En su lugar, implementa una pasarela de captura HTTP/HTTPS que recupera bajo demanda fotogramas JPEG desde un smartphone reciclado que ejecuta un servidor HTTP ligero en la red local (`http://<CAM_IP>:8080/shot.jpg`). El microcontrolador descarga el fotograma en un búfer dinámico en RAM interna de 32 KB y lo despacha de forma asíncrona hacia la API de Telegram mediante transacciones HTTPS multipart/form-data con validación de certificados TLS, combinando la supervisión cloud mediante telemetría MQTT y comandos remotos RPC en ThingsBoard.

---

## 2. Arquitectura de Firmware y Concurrencia Asimétrica Dual-Core

El nodo SafeAccess-IoT orquesta periféricos físicos de seguridad perimetral, actuadores de potencia y servicios de red externos distribuidos según el siguiente esquema de bloques:

<p align="center">
  <img src="docs/img/diagrama_fisico.png" alt="Esquema General de Entradas, Salidas y Red de SafeAccess-IoT" width="850">
</p>

### 2.1 Segregación Asimétrica de Núcleos (xTaskCreatePinnedToCore)

El procesador ESP32 integra dos núcleos de procesamiento independientes: Core 0 (PRO_CPU, Protocol CPU) y Core 1 (APP_CPU, Application CPU). En aplicaciones IoT concurrentes, la pila de red (LwIP), el controlador de radio Wi-Fi 802.11 b/g/n, las capas criptográficas mbedTLS y los protocolos de aplicación (MQTT, HTTP Server, BLE) introducen una latencia impredecible y ráfagas prolongadas de interrupciones de alta prioridad en el planificador del sistema operativo.

Para garantizar determinismo temporal absoluto en la instrumentación física, el firmware impone una segregación estricta de tareas por afinidad de núcleo (`xTaskCreatePinnedToCore`):

* **Core 1 (APP_CPU): Control Físico Determinista y Tiempo Real.** Aloja en exclusiva la lógica de la máquina de estados finita (`vTask_Security_FSM`), el refresco síncrono del display OLED (`vTask_OLED_UI`) y las rutinas de servicio de interrupción (ISR) de los pines GPIO. Al aislar este núcleo de las interrupciones del transceptor Wi-Fi y de los retardos por bloqueos de sockets TCP, el pulso de disparo de $10\ \mu\text{s}$ del sensor ultrasónico y la temporización precisa de microsegundos mediante `esp_timer_get_time()` no sufren *jitter* ni degradación por cambios de contexto de red.
* **Core 0 (PRO_CPU): Pilas de Comunicaciones, Cifrado y Servicios Cloud.** Confinado a la gestión de red (`vTask_WiFi_Manager`), el cliente de telemetría y comandos remotos (`vTask_MQTT_ThingsBoard`), la pasarela de descarga y reenvío de imágenes (`vTask_Telegram_Photo`) y la tarea de actualización de firmware (`vTask_OTA`). Core 0 asume las negociaciones TLS que consumen gran cantidad de ciclos de cómputo y profundidad de pila sin interferir con la respuesta a eventos de seguridad.

El microcontrolador ESP32-WROOM-32 aísla completamente el plano de control físico frente al tráfico de red mediante asignación determinista a nivel de núcleo:

<p align="center">
  <img src="docs/img/concurrencia_dualcore.png" alt="Arquitectura Dual-Core y Sincronización IPC de SafeAccess-IoT" width="900">
</p>

### 2.2 Tabla Maestra de Tareas FreeRTOS

| Nombre Exacto de Tarea | Core | Prioridad (0-24) | Stack (Bytes) | Período / Disparo | Mecanismo IPC Asociado | Propósito Técnico en la Arquitectura |
| :--- | :---: | :---: | :---: | :--- | :--- | :--- |
| `vTask_Security_FSM` | Core 1 | 10 | 4096 | Evento en cola o timeout de 200 ms | `q_gpio_events`, `eg_system_events` (lectura); `q_telemetry_ui`, `q_telegram_alerts` (escritura) | FSM de seguridad física, filtrado multicapa, validación PIN IR, temporización del relé de 5s y refresco del Task Watchdog (TWDT). |
| `vTask_OLED_UI` | Core 1 | 3 | 3072 | Periódica cada 250 ms (`vTaskDelayUntil`) | `q_telemetry_ui` (lectura con `xQueuePeek`) | Renderizado en display SH1106/SSD1306 sobre bus I2C a 400 kHz de IP de red, estado de la cerradura y barra métrica de proximidad. |
| `vTask_WiFi_Manager` | Core 0 | 6 | 4096 | Reactiva por eventos LwIP / bucle de red | `eg_system_events` (lectura / escritura de bits de estado) | Montaje de SPIFFS, conexión STA con Modem-Sleep (`WIFI_PS_MIN_MODEM`) y fallback tras 5 fallos a SoftAP (192.168.4.1) + BLE NimBLE. |
| `vTask_MQTT_ThingsBoard` | Core 0 | 5 | 4096 | Periódica cada 3000 ms tras conexión | `q_telemetry_ui` (lectura con `xQueuePeek`), `eg_system_events` (escritura) | Publicación de telemetría JSON formateada a ThingsBoard y despacho de llamadas RPC remotas (`openDoor`). |
| `vTask_Telegram_Photo` | Core 0 | 5 | 8192 | Asíncrona bajo demanda (`portMAX_DELAY`) | `q_telegram_alerts` (lectura con `xQueueReceive`) | Descarga HTTP en búfer RAM de 32 KB del fotograma del smartphone y transmisión TLS multipart/form-data al Bot de Telegram. |
| `vTask_OTA` | Core 0 | 4 | 8192 | Disparo por evento bajo demanda | `eg_system_events` (espera por `OTA_REQUEST_BIT`) | Descarga de imagen binaria mediante `esp_https_ota`, validación de integridad SHA-256 y conmutación entre slots `ota_0` y `ota_1`. |

### 2.3 Contratos IPC y Sincronización entre Núcleos

La comunicación entre tareas de núcleos distintos y entre rutinas ISR y tareas se desacopla formalmente en `main/include/app_types.h`:

1. **`q_gpio_events` (Cola de eventos de hardware, profundidad 10):**
   * Elementos: Estructuras `gpio_intr_event_t` (tipo de evento `intr_event_type_t` y marca de tiempo en microsegundos `int64_t`).
   * Productor: Rutina ISR alojada en IRAM (`gpio_isr_handler`), disparada por flancos en GPIO 13 (PIR) o GPIO 19 (Timbre), invocando `xQueueSendFromISR` sin bloqueos ni llamadas a funciones del sistema operativo no seguras.
   * Consumidor: `vTask_Security_FSM`, que procesa los eventos desencadenando las fases de medición subsiguientes.
2. **`q_telemetry_ui` (Buzón de estado 1-a-N, profundidad 1):**
   * Elementos: Estructuras `telemetry_msg_t` (estado FSM, distancia en cm, milivoltios de LDR, banderas booleanas de cerrojo y sabotaje, contador de aperturas e IP actual).
   * Productor Único: `vTask_Security_FSM`, que utiliza exclusivamente `xQueueOverwrite()`. Si la cola está llena, el dato antiguo se reemplaza atómicamente por la muestra más reciente sin bloquear al productor.
   * Consumidores Múltiples: `vTask_OLED_UI` (Core 1, cadencia 250 ms) y `vTask_MQTT_ThingsBoard` (Core 0, cadencia 3000 ms). Ambos leen mediante `xQueuePeek()`. Esto evita que una tarea consuma el dato y prive a la otra de la telemetría, eliminando inanición (*starvation*) y contención por semáforos mutex en el bus de datos.
3. **`q_telegram_alerts` (Cola de despacho de videoverificación, profundidad 4):**
   * Elementos: Estructuras `intrusion_alert_t` (distancia desencadenante, lectura de LDR, flags de clasificación de evento y cadena de causa descriptiva).
   * Productor: `vTask_Security_FSM` tras confirmar una intrusión real, sabotaje lumínico o pulsación física de llamada.
   * Consumidor: `vTask_Telegram_Photo`, que permanece en estado bloqueado hasta que entra un paquete en la cola, evitando gasto innecesario de ciclos de CPU en reposo.
4. **`eg_system_events` (Grupo de Eventos Global):**
   Sincronización binaria multi-hilo basada en bits de señalización atómica:
   * `WIFI_CONNECTED_BIT (BIT0)`: Fijan `vTask_WiFi_Manager` al obtener concesión DHCP; desbloquea la actividad en red de ThingsBoard y Telegram.
   * `WIFI_FAILOVER_AP_BIT (BIT1)`: Señalizado si se alcanza el límite de fallos en modo estación (STA); indica que el portal cautivo local está operativo.
   * `RPC_OPEN_DOOR_BIT (BIT2)`: Activado por el callback MQTT de ThingsBoard al recibir la orden remota `openDoor`; consumido por `vTask_Security_FSM` para desbloquear el relé.
   * `OTA_REQUEST_BIT (BIT3)`: Señalizado al detectarse una nueva versión de firmware en los atributos compartidos del servidor IoT.

---

## 3. Mapa Hardware y Justificación de Silicio (pinout.h)

### 3.1 Asignación Física de Pines y Periféricos

| Pin ESP32 | Macro en `pinout.h` | Periférico / Driver ESP-IDF | Modo Operativo | Justificación Técnica, Eléctrica y Restricciones de Silicio |
| :--- | :--- | :--- | :--- | :--- |
| **GPIO 34** | `PIN_LDR_ADC_CHAN` | ADC1 (`ADC_UNIT_1`, `ADC_CHANNEL_6`) | Analógico (Input-Only) | Canal en bloque ADC1 inmune a la radio Wi-Fi. Pin sin resistencias de pull-up/pull-down internas. Requiere divisor resistivo externo ($10\text{ k}\Omega$). Calibración por eFuse (*Line Fitting*). |
| **GPIO 13** | `PIN_PIR_SENSOR` | GPIO Driver (`gpio_config_t`) | Digital In / ISR | Detección volumétrica por flanco de subida (`GPIO_INTR_POSEDGE`). Pull-down interna activada por software (`GPIO_PULLDOWN_ENABLE`). |
| **GPIO 17** | `PIN_HC_TRIG` | GPIO Driver | Salida Push-Pull | Generación del pulso de disparo ultrasónico de $10\ \mu\text{s}$ mediante `ets_delay_us(10)`. |
| **GPIO 16** | `PIN_HC_ECHO` | GPIO Driver / `esp_timer` | Digital In Temporizada | Medición de ancho de pulso con resolución de microsegundos (`esp_timer_get_time()`). Adaptación de niveles: atenuación resistiva de 5V a 3.3V para proteger el pad de silicio. |
| **GPIO 4** | `PIN_IR_RECEIVER` | Periférico RMT RX (`driver/rmt_rx.h`) | Hardware Demodulator | Decodificación por hardware de modulación NEC a $38\text{ kHz}$ con base de tiempos de $1\text{ MHz}$ ($1\text{ tick} = 1\ \mu\text{s}$). Cero sobrecarga de CPU durante la recepción. |
| **GPIO 19** | `PIN_DOORBELL_BTN` | GPIO Driver (`gpio_config_t`) | Digital In / ISR | Pulsador de llamada de puerta. Configurado en flanco de bajada (`GPIO_INTR_NEGEDGE`) con resistencia pull-up interna activada (`GPIO_PULLUP_ENABLE`). |
| **GPIO 21** | `PIN_I2C_SDA` | I2C Master (`driver/i2c_master.h`) | Bus Serie Síncrono | Línea de datos bidireccional I2C Maestro (`I2C_NUM_0`). Comunicación con pantalla OLED SH1106 a $400\text{ kHz}$ Fast-Mode. |
| **GPIO 22** | `PIN_I2C_SCL` | I2C Master (`driver/i2c_master.h`) | Bus Serie Síncrono | Línea de reloj I2C Maestro. Pull-ups internos habilitados y filtros de glitch integrados en el periférico. |
| **GPIO 2** | `PIN_RELAY_LOCK` | GPIO Driver | Salida Push-Pull | Excitación del optoacoplador del módulo de relé de 12V. Nivel bajo forzado en arranque para no alterar el modo strapping de arranque de la ROM. |
| **GPIO 18** | `PIN_BUZZER_PWM` | LEDC PWM (`driver/ledc.h`) | Timer PWM Hardware | Generación de frecuencias audibles (tonos de teclado $1800-2500\text{ Hz}$ y sirena disuasoria a $3200\text{ Hz}$) con resolución de 10 bits (`LEDC_TIMER_10_BIT`) al 50% de duty cycle. |
| **GPIO 25** | `PIN_LED_RED` | GPIO Driver | Salida Push-Pull | LED Rojo de señalización (estado armado / alerta de intrusión activa). Conexión en serie con resistencia limitadora de $330\ \Omega$. |
| **GPIO 26** | `PIN_LED_GREEN` | GPIO Driver | Salida Push-Pull | LED Verde de señalización (acceso concedido / cerradura abierta). Conexión en serie con resistencia limitadora de $330\ \Omega$. |

### 3.2 Decisiones de Ingeniería de Silicio y Protecciones Eléctricas

1. **Incompatibilidad Crítica entre ADC2 y Módem Wi-Fi:**
   En el silicio del ESP32, el bloque de conversión analógico-digital ADC2 (canales asociados a GPIOs 0, 2, 4, 12, 13, 14, 15, 25, 26, 27) comparte circuitos analógicos de polarización y multiplexores con el transmisor/receptor de radiofrecuencia (RF). Cada vez que la pila de red Wi-Fi o Bluetooth entra en transmisión activa, el hardware toma control exclusivo del ADC2, devolviendo lecturas erróneas o bloqueos por timeout (`ESP_ERR_TIMEOUT`). Por diseño, la monitorización continua de la fotorresistencia LDR se mapea exclusivamente en el canal **ADC1_CH6 (GPIO 34)**, garantizando lecturas estables en milivoltios sin importar la intensidad de tráfico Wi-Fi en Core 0.
2. **Naturaleza Input-Only y Polarización de GPIO 34:**
   Los pines GPIO 34, 35, 36 (SENSOR_VP) y 39 (SENSOR_VN) carecen de circuitos de salida push-pull y de resistencias internas programables de pull-up o pull-down en el silicio. Por lo tanto, GPIO 34 se implementa como divisor de tensión puramente resistivo en placa: el LDR se conecta hacia la línea de alimentación de $3.3\text{ V}$ y una resistencia de precisión de $10\text{ k}\Omega \pm 1\%$ drena hacia masa (GND). La lectura se calibra en tensión utilizando las curvas de eFuse integradas de fábrica en el chip (`adc_oneshot_get_calibrated_result`).
3. **Acondicionamiento de Señal y Adaptación de Niveles en HC-SR04:**
   El módulo sensor ultrasónico HC-SR04 opera nominalmente a $5.0\text{ V DC}$ para polarizar adecuadamente sus transductores piezoeléctricos. La línea de disparo (Trigger, GPIO 17) tolera el nivel de salida de $3.3\text{ V}$ del ESP32 para iniciar la ráfaga de 8 ciclos a $40\text{ kHz}$. Sin embargo, la línea de retorno (Echo) emite pulsos de nivel TTL a $5.0\text{ V}$, tensión que destruiría las puertas de óxido de silicio del GPIO 16 (cuyo límite absoluto es $3.6\text{ V}$). Se implementa un divisor resistivo pasivo que atenúa la señal:
   $$V_{\text{out}} = V_{\text{in}} \cdot \frac{R_2}{R_1 + R_2} = 5.0\text{ V} \cdot \frac{2.2\text{ k}\Omega}{1.0\text{ k}\Omega + 2.2\text{ k}\Omega} \approx 3.43\text{ V}$$
   Esta tensión se encuentra dentro del rango seguro garantizado de nivel alto $V_{\text{IH}}$ del microcontrolador.
4. **Demodulación NEC por Hardware mediante Periférico RMT RX:**
   En lugar de muestrear el tren de pulsos infrarrojos de $38\text{ kHz}$ mediante polling o interrupciones software periódicas (lo que degradaría la capacidad de cómputo del microcontrolador), el receptor TSOP1838 se conecta directamente al canal hardware del Remote Control Peripheral (`RMT RX`) en GPIO 4. El periférico digitaliza directamente los anchos de pulso en un búfer de memoria de anillo interna sin intervención de la CPU, decodificando tramas de 32 bits según el protocolo NEC.
5. **Aislamiento Eléctrico, Supresión de Transitorios Inductivos y Presupuesto de Masa:**
   La bobina del electroimán/solenoide de 12V demanda picos de corriente entre $0.6\text{ A}$ y $1.0\text{ A}$ durante la apertura mecánica.
   * **Diodo Flyback:** En el instante de corte de la corriente por el contacto del relé, la inductancia del devanado induce una fuerza contraelectromotriz (f.c.e.m.) negativa de cientos de voltios ($V = -L \frac{di}{dt}$) que generaría cebado por arco en los contactos mecánicos y picos destructivos por acoplamiento capacitivo hacia las líneas de alimentación. Se instala en paralelo directo a los bornes de la bobina un diodo rectificador rápido **1N4007** en polarización inversa (cátodo conectado a $+12\text{ V DC}$, ánodo a retorno GND de potencia).
   * **Masa Unificada:** La referencia de GND de la fuente externa de $12\text{ V DC} / 2\text{ A}$ se une físicamente en un único punto común con el plano de GND del ESP32, garantizando el mismo potencial cero y evitando bucles de masa (*ground loops*).
   * **Limitación de Corriente por GPIO:** Las salidas lógicas que atacan los LEDs verde y rojo (GPIO 25 y 26) incluyen resistencias en serie de $330\ \Omega$, fijando la corriente de drenaje a $\sim 6\text{ mA}$ por pad, muy por debajo del límite estricto de silicio ($12\text{ mA}$ recomendado, $20\text{ mA}$ máximo absoluto), evitando disparos del circuito de *Brownout Reset* del microcontrolador.

---

## 4. Flujo de Seguridad Multicapa y Máquina de Estados Finita (FSM)

### 4.1 Definición de la FSM de Seguridad (`security_fsm.c`)

La lógica central de control se modela como una máquina de estados finita determinista síncrona/asíncrona (`security_state_t`):

<p align="center">
  <img src="docs/img/fsm_seguridad.png" alt="Máquina de Estados Finita FSM de Seguridad Multicapa" width="850">
</p>

1. **`SEC_STATE_ARMED_IDLE` (Estado Reposo Armado):**
   Relé desenergizado (cerradura bloqueada), LED rojo fijo encendido, LED verde apagado. La tarea bloquea de forma pasiva en la cola `q_gpio_events` esperando eventos de interrupción hardware con un timeout máximo de $200\text{ ms}$. En cada ciclo de espera satisfecha o por expiración de timeout, la tarea invoca `esp_task_wdt_reset()`. Periódicamente, muestrea el nivel analógico del LDR para verificar la integridad lumínica perimetral.
2. **`SEC_STATE_VERIFYING_PRESENCE` (Verificación Multicapa Activa):**
   Se accede inmediatamente tras recibir un evento `INTR_EVT_PIR_MOTION` generado por la ISR de GPIO 13. En este estado, el microcontrolador no genera ninguna alarma acústica; ejecuta la validación física en dos pasos:
   * Emite el pulso Trigger de $10\ \mu\text{s}$ en GPIO 17 y mide la duración del nivel alto en GPIO 16 (Echo).
   * Calcula la distancia física en centímetros: $\text{Distancia (cm)} = \frac{t_{\text{eco}}\ (\mu\text{s})}{58.0}$.
   * Si la distancia leída es $\ge 100\text{ cm}$ o si el pulso de eco expira por timeout (sin obstáculo en la zona próxima), el evento se clasifica como **falsa alarma** térmica. El sistema descarta la alerta y retorna de inmediato a `SEC_STATE_ARMED_IDLE`, evitando falsas notificaciones.
   * Si la distancia medida es $< 100\text{ cm}$, se confirma la presencia de un cuerpo físico a corta distancia y se conmuta a `SEC_STATE_ALARM_INTRUSION`.
3. **`SEC_STATE_ALARM_INTRUSION` (Alarma de Intrusión Confirmada):**
   Activación de la sirena de advertencia en GPIO 18 modulando PWM con el periférico LEDC a una frecuencia fija disuasoria de $3200\text{ Hz}$. Parpadeo del LED rojo. Empaquetado inmediato de una estructura `intrusion_alert_t` con los valores de medición y encolado mediante `xQueueSend` hacia `q_telegram_alerts` para disparar la captura fotográfica remota.
4. **`SEC_STATE_SABOTAGE_ALERT` (Detección de Sabotaje Óptico):**
   Si durante el muestreo en reposo el canal ADC1_CH6 registra una caída abrupta de tensión por debajo del umbral de seguridad fijado en código (`LDR_SABOTAGE_MV_MIN = 250 mV`) mientras la puerta está bloqueada, se interpreta como un intento de manipulación física, sabotaje por oclusión intencionada del sensor o corte de línea eléctrica. Se activa una señal acústica continua de $3000\text{ Hz}$, se marca la bandera `sabotage_detected = true` y se despacha una alerta prioritaria a Telegram.
5. **`SEC_STATE_ACCESS_GRANTED` (Desbloqueo de Acceso Autorizado):**
   Activación de la bobina del relé en GPIO 2 (nivel lógico alto), encendido de LED verde, apagado de LED rojo y emisión de un pitido breve de confirmación de maniobra ($2500\text{ Hz}$ durante $150\text{ ms}$). Se registra la marca de tiempo límite en microsegundos:
   $$\text{unlock\_deadline\_us} = \text{esp\_timer\_get\_time}() + 5\,000\,000\ \mu\text{s}$$
   El estado se retiene de forma determinista durante exactamente 5 segundos. Transcurrido este intervalo, el relé conmuta a nivel bajo, el solenoide vuelve a su posición de reposo por muelle mecánico, se incrementa el contador local `access_count` y la FSM retorna a `SEC_STATE_ARMED_IDLE`.

### 4.2 Mecanismos de Apertura de Cerradura

El sistema ofrece dos vías de acceso autorizadas independientes que desembocan en la misma acción física sobre el relé:

* **Autenticación Local por Teclado Infrarrojo (TSOP1838 / RMT):**
  El usuario introduce un PIN numérico de 4 dígitos desde un mando a distancia estándar (protocolo NEC). Cada pulsación genera una captura hardware en el periférico RMT que `hal_ir_check_pin()` acumula en un búfer volátil interno emitiendo una confirmación sonora de tecla ($2000\text{ Hz}$, $50\text{ ms}$). Una vez completados los 4 dígitos, la cadena resultante se compara con `cfg.ir_pin` (almacenado en SPIFFS). Si coincide, se fuerza la transición a `SEC_STATE_ACCESS_GRANTED`.
* **Comando Remoto RPC desde ThingsBoard Cloud:**
  El operador remoto puede emitir la función RPC `"openDoor"` desde el cuadro de mando de ThingsBoard. El cliente MQTT (`vTask_MQTT_ThingsBoard`) recibe el mensaje JSON en el topic de suscripción `v1/devices/me/rpc/request/+`, valida la orden y activa atómicamente el bit `RPC_OPEN_DOOR_BIT` en el grupo de sincronización `eg_system_events`. La FSM en Core 1 detecta el bit levantado y ejecuta la misma maniobra de apertura temporizada de 5 segundos, retornando confirmación telemétrica de estado.

---

## 5. Subsistema de Red, Provisión Dual y Resiliencia

### 5.1 Provisión Dual contra Credenciales Cableadas

Para evitar la práctica insegura de codificar contraseñas en duro en los fuentes (`#define WIFI_SSID "..."`), el sistema desacopla los parámetros de conexión y credenciales de servicios almacenándolos en texto plano dentro de la partición de almacenamiento virtual SPIFFS, en la ruta `/spiffs/wifi_config.txt`.

En el arranque, `wifi_manager_init()` monta la partición `storage`, abre el fichero mediante la API VFS POSIX estándar (`fopen`, `fgets`, `fclose`) y carga en memoria la estructura `sys_config_t` con los pares clave-valor requeridos:
* `WIFI_SSID` / `WIFI_PASS`: Credenciales de la infraestructura de red local.
* `TB_TOKEN`: Token de autenticación del dispositivo en la plataforma ThingsBoard.
* `TG_BOT_TOKEN` / `TG_CHAT_ID`: Token del bot de Telegram y Chat ID destino.
* `CAM_IP`: Dirección IPv4 estática asignada al smartphone que aloja el servidor de imagen.
* `IR_PIN`: Código PIN de 4 dígitos para apertura física por mando infrarrojo.

### 5.2 Algoritmo de Failover y Provisión en Caliente

El subsistema de red implementa una máquina de estados finita con conmutación en caliente hacia un modo autónomo de provisión dual (SoftAP + BLE) tras superar el umbral de reintentos:

<p align="center">
  <img src="docs/img/fsm_red_failover.png" alt="Máquina de Estados de Conectividad y Provisión Dual Failover" width="850">
</p>

* **Regla de Oro LwIP:** Las interfaces por defecto `esp_netif_create_default_wifi_sta()` y `esp_netif_create_default_wifi_ap()` se crean **una única vez** en toda la vida del proceso dentro de `wifi_manager_init()`. Reinstanciarlas durante los reintentos provocaría aserciones críticas y kernel panic en la pila de red LwIP.
* **Conmutación a Failover:** Si la conexión a la infraestructura falla 5 veces consecutivas (`s_retry_count >= 5`), el manejador conmuta la radio a modo `WIFI_MODE_APSTA`, levantando el Punto de Acceso local con SSID `SafeAccess_Setup_AP` (sin contraseña, pasarela en `192.168.4.1`).
* **Servicios de Provisión Concurrentes:**
  * **Servidor HTTP Embebido (`esp_http_server`):** Sirve la página estática `/spiffs/index.html` en la raíz `/`. Procesa peticiones `POST /save`, extrayendo los nuevos parámetros desde el cuerpo del formulario HTTP, reescribiendo `/spiffs/wifi_config.txt` y forzando un reinicio ordenado con `esp_restart()`.
  * **Baliza BLE GATT (Pila NimBLE):** Publica el servicio primario de provisión `SafeAccess-IoT-Prov`, permitiendo a una aplicación móvil escribir los parámetros de configuración mediante características GATT con permisos de escritura.

### 5.3 Videoverificación Móvil por Telegram (`telegram_cam.c`)

El subsistema aprovecha las prestaciones de red local de la aplicación móvil *IP Webcam* ejecutada en un teléfono inteligente secundario conectado a la misma subred:

1. La tarea `vTask_Telegram_Photo` permanece bloqueada en `xQueueReceive(q_telegram_alerts, &alert, portMAX_DELAY)`.
2. Al desencadenarse una alerta, reserva dinámicamente en el heap interno de la SRAM un búfer contiguo de memoria:
   ```c
   uint8_t *jpeg_ram_buf = (uint8_t *)malloc(MAX_JPEG_SIZE); /* 32 KB */
   ```
3. Ejecuta una petición HTTP GET de transporte simple hacia el endpoint:
   `http://<CAM_IP>:8080/shot.jpg`
   El payload recibido se vuelca secuencialmente en el búfer dinámico, controlando que el tamaño del fotograma no exceda la capacidad reservada.
4. Una vez alojado el JPEG en RAM, inicializa un cliente seguro `esp_http_client` apuntando a:
   `https://api.telegram.org/bot<TG_BOT_TOKEN>/sendPhoto`
5. Configura la cabecera HTTP `Content-Type` como `multipart/form-data; boundary=----SafeAccessBoundary`.
6. Ensambla y transmite el flujo binario en bloques hacia la conexión TLS (validada contra el almacén integrado de certificados raíz `esp_crt_bundle_attach`):
   * Campo `chat_id`: Identificador del usuario destino.
   * Campo `caption`: Mensaje de texto formateado con la causa de la activación (intrusión por distancia, sabotaje o timbre), distancia medida y fecha/hora.
   * Campo `photo`: Flujo binario del JPEG extraído del búfer en RAM.
7. **Control Riguroso de Memoria (Prevención de Fugas):** En una cláusula `goto cleanup` garantizada en todas las ramas de salida (tanto en caso de éxito como en caídas de socket TCP o errores HTTP 4xx/5xx), se invoca inexcusablemente:
   ```c
   free(jpeg_ram_buf);
   esp_http_client_cleanup(client);
   ```
   Esto garantiza la liberación íntegra de los 32 KB de heap interno, evitando la fragmentación de la memoria en ejecuciones continuadas.

### 5.4 Telemetría y Control Remoto Cloud (`mqtt_tb.c`)

* **Publicación Periódica:** Cada 3000 ms, `vTask_MQTT_ThingsBoard` recupera el estado del sistema mediante `xQueuePeek(q_telemetry_ui, ...)` y compone una cadena JSON sin formatear utilizando la librería `cJSON`:
  ```json
  {
    "distance_cm": 42.5,
    "ldr_mv": 1820,
    "lock_open": false,
    "sabotage": false,
    "access_count": 7
  }
  ```
  Se publica con nivel de calidad de servicio QoS 1 en el topic MQTT `v1/devices/me/telemetry`. Tras la llamada a `esp_mqtt_client_publish()`, se invoca inmediatamente `free(json_str)` y `cJSON_Delete(root)`, eliminando fugas de memoria en cada ciclo.
* **Control Remoto Bidireccional (RPC):** El dispositivo se suscribe al topic `v1/devices/me/rpc/request/+`. Al recibir una carga útil JSON de método `openDoor`:
  ```json
  {"method": "openDoor", "params": {}}
  ```
  El parser extrae el método, activa el bit `RPC_OPEN_DOOR_BIT` en `eg_system_events` para que Core 1 accione el relé, y responde en el topic `v1/devices/me/rpc/response/<id>` con `{"status": "success", "lock_open": true}`.

### 5.5 Dual-OTA y Supervisión por Watchdog (TWDT)

* **Dual-OTA con Anti-Rollback:** El particionado divide el espacio de código en dos ranuras balanceadas de $1472\text{ KB}$ (`ota_0` y `ota_1`). Al emitirse una actualización mediante `vTask_OTA`, la rutina `esp_https_ota()` descarga el nuevo binario a través de TLS, verificando el certificado del servidor y escribiendo la imagen sobre la partición inactiva. Al completarse, conmuta el sector de control en `otadata` y reinicia el chip.
  La nueva versión arranca en estado de prueba (`ESP_OTA_IMG_PENDING_VERIFY`). En `app_main()`, únicamente tras verificar que todos los periféricos críticos y subsistemas inicializan con `ESP_OK`, se invoca:
  ```c
  esp_ota_mark_app_valid_cancel_rollback();
  ```
  Si el nuevo firmware sufriera un fallo crítico de arranque o reinicio por watchdog antes de ejecutar dicha instrucción, el bootloader revierte de forma totalmente autónoma a la ranura funcional anterior en el siguiente encendido.
* **Task Watchdog Timer (TWDT):** Configurado a nivel de sdkconfig con un tiempo de expiración de 5 segundos (`CONFIG_ESP_TASK_WDT_TIMEOUT_S=5`). La tarea crítica `vTask_Security_FSM` se suscribe activamente al TWDT mediante `esp_task_wdt_add(NULL)`. En cada iteración del bucle, se reasegura el sistema mediante `esp_task_wdt_reset()`. Cualquier bloqueo no controlado en una llamada a un driver periférico disparará un volcado de trazas de registro (backtrace) por el puerto serie y forzará el reinicio del microcontrolador.

---

## 6. Mapa de Particiones y Estructura del Repositorio

### 6.1 Tabla de Particionamiento Flash (`partitions.csv`)

La tabla de particiones personalizada excede el esquema básico por defecto para dar cabida a dos ranuras idénticas de firmware y un sistema de archivos para recursos estáticos, optimizada para memorias SPI Flash de 4 MB ($0\text{x}400000$ bytes):

```csv
# Name,   Type, SubType, Offset,   Size,     Flags
nvs,      data, nvs,     0x009000, 0x006000,
phy_init, data, phy,     0x00F000, 0x001000,
otadata,  data, ota,     0x010000, 0x002000,
ota_0,    app,  ota_0,   0x020000, 0x170000,
ota_1,    app,  ota_1,   0x190000, 0x170000,
storage,  data, spiffs,  0x300000, 0x100000,
```

* **Alineamiento estricto a 64 KB ($0\text{x}10000$):** Las particiones ejecutables `ota_0` (offset $0\text{x}020000$) y `ota_1` (offset $0\text{x}190000$, resultante de $0\text{x}020000 + 0\text{x}170000$) se alinean a múltiplos exactos de 64 KB, requisito arquitectónico impuesto por la MMU del ESP32 para el mapeo en el espacio de memoria virtual de instrucciones y datos (IROM/DROM).
* **Partición `storage` (SPIFFS de 1024 KB):** Espacio montado bajo el Virtual File System (VFS) en `/spiffs` que almacena los archivos estáticos de configuración y el portal web.

### 6.2 Árbol de Directorios del Proyecto

```
safeaccess_iot/
├── .gitignore                     # Exclusión de build/, sdkconfig y binarios temporales
├── CMakeLists.txt                 # CMakeLists de nivel raíz (definición de proyecto)
├── sdkconfig.defaults             # Configuración congelada (Flash 4MB, WDT 5s, NimBLE, TLS)
├── partitions.csv                 # Mapa de memoria Flash 4MB (Dual-OTA + NVS + SPIFFS)
├── docs/                          # Documentación técnica y diagramas de arquitectura
│   └── img/                       # Esquemas vectoriales y capturas (FSM, IPC, bloques)
├── spiffs_image/                  # Activos empaquetados en la partición 'storage'
│   ├── wifi_config.txt            # Credenciales desacopladas, tokens cloud y variables
│   └── index.html                 # Portal web cautivo embebido para modo Failover
├── components/                    # Directorio reservado para componentes externos aislados
└── main/                          # Componente principal de la aplicación
    ├── CMakeLists.txt             # Registro de fuentes, includes y regla de imagen SPIFFS
    ├── include/                   # Cabeceras públicas y contratos de tipos
    │   ├── pinout.h               # Asignación de pines con inmunidad de silicio
    │   ├── app_types.h            # Estructuras IPC, bits EventGroup y estados FSM
    │   ├── hal_sensors.h          # Drivers LDR (ADC1), PIR, HC-SR04 y receptor RMT IR
    │   ├── hal_actuators.h        # Drivers relé 12V, zumbador PWM LEDC y LEDs de estado
    │   ├── oled_ui.h              # Interfaz SSD1306 sobre bus I2C nativo (i2c_master.h)
    │   ├── wifi_manager.h         # Gestor Wi-Fi STA, Modem-Sleep, SoftAP y BLE GATT
    │   ├── mqtt_tb.h              # Cliente MQTT hacia ThingsBoard (Telemetría + RPC)
    │   ├── telegram_cam.h         # Cliente HTTP GET / HTTPS POST multipart Telegram
    │   ├── ota_manager.h          # Verificación de arranque y lógica Dual-OTA
    │   └── security_fsm.h         # Orquestador determinista de seguridad física (Core 1)
    └── src/                       # Implementación modular en C (estándar GNU17)
        ├── hal_sensors.c          # Adquisición determinista, calibración eFuse e ISRs
        ├── hal_actuators.c        # Control de transitorios en relé, tonos y señalización
        ├── oled_ui.c              # Tarea HMI desacoplada (lectura con xQueuePeek)
        ├── wifi_manager.c         # FSM de conectividad, portal cautivo HTTP y NimBLE
        ├── mqtt_tb.c              # Serialización JSON (cJSON) y procesamiento de RPC
        ├── telegram_cam.c         # Manejo dinámico de búfer JPEG en RAM y despacho TLS
        ├── ota_manager.c          # Validación de partición y cancelación de rollback
        ├── security_fsm.c         # Lazo cerrado determinista y alimentación de TWDT
        └── main.c                 # app_main(): NVS, colas IPC y pinning dual-core
```

---

## 7. Guía de Compilación, Configuración y Despliegue

### 7.1 Requisitos Previos y Cadena de Herramientas
* Sistema Operativo: Ubuntu 22.04 LTS / Debian 12 / WSL2 sobre Windows 10/11.
* Herramientas: ESP-IDF v5.1 o superior instalado y exportado en el entorno de la shell (`. $HOME/esp/esp-idf/export.sh`).
* Dependencias de compilación: `cmake`, `ninja-build`, `python3`, `esptool.py`.

### 7.2 Estructura del Fichero `spiffs_image/wifi_config.txt`

Antes de flashear, editar o verificar el archivo `spiffs_image/wifi_config.txt` con los valores específicos de la red local y las credenciales cloud. Cada parámetro debe figurar en una línea con la sintaxis exacta `CLAVE=VALOR`:

```ini
WIFI_SSID=MiRedWifiLocal
WIFI_PASS=MiPasswordSegura123
TB_TOKEN=A1b2C3d4E5f6G7h8I9j0
TG_BOT_TOKEN=123456789:ABCdefGHIjklMNOpqrSTUvwxYZ
TG_CHAT_ID=987654321
CAM_IP=192.168.1.50
IR_PIN=1234
```

### 7.3 Configuración del Smartphone para Videoverificación
1. Instalar la aplicación gratuita **IP Webcam** (desarrollada por Pavel Khlebovich) desde Google Play Store en el smartphone Android en desuso.
2. Abrir la aplicación, entrar en *Video preferences* y seleccionar una resolución moderada para minimizar el tamaño del frame JPEG (recomendado: $640 \times 480$ o $320 \times 240$ píxeles).
3. Desplazarse al final del menú principal y pulsar en **Start server**.
4. La aplicación mostrará en pantalla la dirección IP y el puerto asignados por el router local (por ejemplo, `http://192.168.1.50:8080`).
5. Asignar dicha dirección IP al campo `CAM_IP` dentro de `spiffs_image/wifi_config.txt`.
6. Comprobar la captura desde cualquier navegador web conectado a la misma Wi-Fi accediendo a la URL directa del fotograma: `http://192.168.1.50:8080/shot.jpg`. Debe descargarse instantáneamente una captura estática en formato JPEG.

### 7.4 Comandos de Compilación, Flasheo y Monitorización

Abrir una terminal con el entorno ESP-IDF cargado y situarse en la raíz del proyecto `safeaccess_iot`:

```bash
# 1. Establecer el silicio objetivo en ESP32
idf.py set-target esp32

# 2. Compilar el árbol de fuentes, generar tabla de particiones e imagen SPIFFS
idf.py build

# 3. Flashear la memoria Flash SPI y la partición de almacenamiento 'storage'
# (Sustituir /dev/ttyUSB0 por el puerto serie correspondiente, ej. COM3 en Windows)
idf.py -p /dev/ttyUSB0 flash

# 4. Abrir la consola serie interactiva para monitorizar trazas y diagnósticos
idf.py -p /dev/ttyUSB0 monitor
```

*Nota:* Para ejecutar el ciclo completo de compilación, flasheo y apertura inmediata del monitor en un solo paso, ejecutar:
```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

Para salir del monitor serie de ESP-IDF, pulsar la combinación de teclado `Ctrl + ]`.

### 7.5 Verificación en Silicio durante el Arranque

Al inicializarse el dispositivo, el monitor serie debe reportar una secuencia limpia similar a la siguiente:

```text
I (310) SAFEACCESS_MAIN: === Iniciando Firmware SafeAccess-IoT (ESP32 Dual-Core) ===
I (320) NVS: Almacenamiento no volatil inicializado correctamente.
I (330) IPC: Colas q_gpio_events, q_telemetry_ui y q_telegram_alerts creadas.
I (340) HAL_ACT: Rele, Buzzer LEDC y LEDs inicializados en modo seguro.
I (350) HAL_SENS: ADC1 calibrado por eFuse, HC-SR04 y periferico RMT RX configurados.
I (370) OLED: Display SH1106 detectado en bus I2C a 400 kHz (Addr: 0x3C).
I (390) WIFI_MGR: Particion SPIFFS montada. Fichero wifi_config.txt leido con exito.
I (410) OTA_MGR: Firmware validado. Anti-rollback cancelado satisfactoriamente.
I (420) SAFEACCESS_MAIN: Desplegando vTask_Security_FSM y vTask_OLED_UI en Core 1.
I (430) SAFEACCESS_MAIN: Desplegando vTask_WiFi_Mgr, vTask_MQTT_TB, vTask_Telegram_Cam y vTask_OTA en Core 0.
I (440) SAFEACCESS_MAIN: Secuencia de arranque completada. Heap libre interno: 214580 bytes.
```