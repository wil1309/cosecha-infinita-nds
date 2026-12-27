# Cosecha Infinita — Hacienda Biscucuy (Nintendo DS / Cartucho R4)

Port nativo en C (`libnds` + `gl2d` + `libfat`) con los **10 mundos, 40 niveles y 7 jefes** exportados desde la version web.

## Como obtener el archivo `CosechaInfinita.nds`

### Opcion A — Compilar gratis en GitHub Actions (sin instalar nada)
1. Crea un repositorio nuevo en GitHub (por ejemplo `cosecha-infinita-nds`).
2. Sube el contenido de esta carpeta (incluyendo la carpeta oculta `.github/workflows/build-nds.yml`).
3. Ve a la pestaña **Actions** → selecciona **Build Nintendo DS R4 (.nds)** → **Run workflow**.
4. Cuando termine (unos 1–2 minutos), descarga el artefacto **`CosechaInfinita-R4-NDS`**.
5. Descomprime y obtendras **`CosechaInfinita.nds`**.

### Opcion B — Compilar en tu PC con devkitPro
1. Instala `devkitPro` seleccionando el paquete **nds-dev** (`libnds`, `libfat-nds`, `ndstool`).
2. Abre la terminal MSYS2 de devkitPro dentro de esta carpeta y ejecuta:
   ```bash
   make
   ```
3. Se generara `CosechaInfinita.nds`.

## Como instalarlo en tu cartucho R4
1. Saca la tarjeta microSD del cartucho R4 y conectala al PC.
2. Copia `CosechaInfinita.nds` dentro de la carpeta de juegos (por ejemplo `juegos/` o la raiz de la microSD).
3. Inserta la microSD en el R4, enciende la Nintendo DS / 3DS y selecciona **Cosecha Infinita**.
4. Si tu R4 soporta DLDI/FAT, el progreso se guarda automaticamente en `fat:/CosechaInfinita/save.dat`.

## Controles
- **Cruceta** (o botones tactiles `<` `>`): Mover izquierda / derecha
- **A / B / Arriba** (o tactil `SALTAR`): Saltar (altura variable)
- **X**: Reiniciar nivel
- **L / R**: Cambiar de mundo (desbloqueados o en modo TEST)
- **SELECT**: Activar / desactivar modo TEST
- **START**: Pausa
- **Pantalla tactil**: Selector `M1..M10`, `TEST`, `REINICIO`, `AUDIO` y controles `< > SALTAR`

## Notas tecnicas
- Pantallas dobles nativas de Nintendo DS (`256×192`, 2D hardware `gl2d` arriba + HUD y tactil 16-bit abajo).
- No usa efecto 3D (el modo DS del R4 es exclusivamente 2D).
- Aun no incluye musica `mp3` ni efectos de sonido (el boton `AUDIO` guarda la preferencia).
