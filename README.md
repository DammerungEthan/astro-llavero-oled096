# astro-llavero-oled096

Llavero interactivo con ESP32 y pantalla OLED de 0,96": ojos animados, minijuegos, ciencia y astronomía.

## Funciones
- **Juegos:** Nave espacial, Pong, Electrón saltarín y Mini Grand Prix
- **Aprendizaje:** derivadas e integrales, tabla periódica y clave Morse
- **Astronomía:** sistema solar, fases lunares, planetas visibles, eclipses y efemérides
- **En línea:** noticias de astronomía y próximos lanzamientos
- **En reposo:** ojos con expresiones y animaciones de ciencia

## Hardware
| Componente | Conexión |
|---|---|
| OLED SSD1306 128x64 (I2C, dirección 0x3C) | SDA 6, SCL 7 |
| Botón ARRIBA | GPIO 1 |
| Botón ABAJO | GPIO 0 |
| Botón FIRE | GPIO 3 |

Los botones van entre el pin y GND (usan la resistencia pull-up interna).

## Instalación
1. Instala el soporte para ESP32 en Arduino IDE.
2. Instala las librerías **Adafruit GFX** y **Adafruit SSD1306**.
3. Escribe tu red en `WIFI_SSID` y `WIFI_PASS`.
4. Ajusta `LAT_DEG`, `LON_DEG` y `TZ_HOURS` a tu ubicación (por defecto, Medellín).
5. Selecciona tu placa, compila y sube.

## Controles en reposo
| Acción | Resultado |
|---|---|
| FIRE | Abrir el menú (desde los ojos o una animación) |
| ARRIBA, toque corto | Calendario |
| ARRIBA, 2 segundos | Noticias |
| ABAJO, toque corto | Cambiar animación |
| ABAJO, 2 segundos | Lanzamientos |

En la mayoría de las pantallas, mantén ARRIBA + ABAJO para salir.

## Fuentes de datos
- Noticias: [Universe Today](https://www.universetoday.com)
- Lanzamientos: [The Space Devs](https://thespacedevs.com)

## Licencia
MIT. Consulta el archivo `LICENSE`.
