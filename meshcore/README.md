# Compagnon MeshCore en UART, Pro Micro nRF52840 + SX1262

Base : MeshCore (github.com/meshcore-dev/MeshCore) main 0ec9083 (10/12/2026, v1.19.0) + 0001-*.patch.
Environnement : `ProMicro_companion_radio_serial` (variants/promicro).

## Deux variantes
- `ProMicro_companion_radio_serial` : UART + USB.
- `ProMicro_companion_radio_serial_ble` : UART + USB + BLE (appli téléphone), code PIN 123456 sans écran
  (modifiable dans l'appli). RAM 62 %. Toutes les interfaces reçoivent chaque trame : un seul client
  à la fois en pratique (le téléphone pour configurer, puis le TomTom), sinon ils se volent les messages en attente.

## Flasher
Double-appui sur RST (GND) : le lecteur NICENANO apparaît, y copier le .uf2.

## Liaisons
- UART compagnon : D0 = P0.08 = RX, D1 = P0.06 = TX, 115200 8N1, 3,3 V.
  TX du Pro Micro -> RX du TomTom, RX du Pro Micro <- TX du TomTom, masse commune.
- Même trames que l'USB (`<` + longueur LE 16 bits + données vers la radio, `>` dans l'autre sens).
- L'USB reste actif (config via l'appli/flasher web MeshCore). Les réponses partent sur les deux.
- GPS désactivé (le pilote GPS Promicro utilise aussi Serial1).

## Câblage SX1262 attendu (variante promicro de MeshCore)
| SX1262 | Pro Micro | nRF |
|---|---|---|
| NSS | D13 | P1.13 |
| SCK | D12 | P1.11 |
| MOSI | D14 | P1.15 |
| MISO | D15 | P0.02 |
| BUSY | D16 | P0.29 |
| DIO1 | D11 | P0.10 |
| RESET | D10 | P0.09 |
| RXEN | D2 | P0.17 (si le module en a une) |
DIO2 = commutateur RF, TCXO 1,8 V sur DIO3, alim 3,3 V.

## Compiler
```
git clone https://github.com/meshcore-dev/MeshCore && cd MeshCore
git checkout 0ec9083 && git am ../tt-mesh-ui/meshcore/0001-*.patch
pio run -e ProMicro_companion_radio_serial -t create_uf2
```
