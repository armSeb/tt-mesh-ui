[English](meshcore.md) · **Français**

# Radio MeshCore

L'appli MeshCore de tt-mesh-ui parle à une radio **compagnon** [MeshCore](https://github.com/meshcore-dev/MeshCore)
branchée sur l'UART0 du TomTom (`/dev/ttySAC0`, 115200 8N1, 3,3 V), avec le même protocole que l'appli
du téléphone (trames `<` + longueur 16 bits LE + données vers la radio, `>` dans l'autre sens).

Montage testé : **Pro Micro nRF52840** (clone nice!nano) + module **SX1262** (HT-RA62), firmware
compagnon MeshCore v1.19.0 avec le patch `meshcore/0001-*.patch`, qui ajoute un vrai UART matériel
au compagnon série (l'officiel ne parle que sur l'USB), et `0002-*.patch`, qui permet au TomTom
d'allumer et d'éteindre le Bluetooth de la radio (`get ble`, `set ble on|off` dans la CLI).

## Firmware

    git clone https://github.com/meshcore-dev/MeshCore && cd MeshCore
    git checkout 0ec9083 && git am ../tt-mesh-ui/meshcore/0*.patch
    pio run -e ProMicro_companion_radio_serial -t create_uf2

Deux variantes :

- `ProMicro_companion_radio_serial` : UART + USB.
- `ProMicro_companion_radio_serial_ble` : UART + USB + BLE (appli du téléphone), code PIN 123456
  (modifiable dans l'appli). Toutes les interfaces reçoivent chaque trame : en pratique un seul client
  à la fois (le téléphone pour configurer, puis le TomTom), sinon ils se volent les messages en attente.

Flasher : double appui sur RST (reset à la masse), le lecteur `NICENANO` apparaît, y copier le `.uf2`.

## Câblage

UART compagnon : **D0 = P0.08 = RX**, **D1 = P0.06 = TX**. TX du Pro Micro vers RX du TomTom, RX du
Pro Micro depuis TX du TomTom, masse commune. Emplacement de l'UART0 sur le TomTom :
[hardware.fr.md](hardware.fr.md). L'USB du Pro Micro reste actif ; le GPS du firmware est désactivé
(son pilote utilise aussi Serial1).

SX1262 (variante `promicro` de MeshCore) :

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

DIO2 = commutateur RF, TCXO 1,8 V sur DIO3, alimentation 3,3 V.

## Côté TomTom

- La radio est ouverte une fois la carte SD montée (ou après 25 s sans carte), pour relire
  l'historique `tt-mesh-ui/meshcore/messages.txt`.
- Au branchement : identification, heure (GPS, sinon celle de la radio règle le TomTom), contacts,
  canaux, messages en attente. Après une veille profonde, les messages reçus par la radio sont relus.
- Horloge de la radio : dès que le GPS a un fix, son heure part vers la radio, puis toutes les
  30 minutes. Une horloge MeshCore ne recule jamais (les autres prendraient ses messages pour des
  rejeux) : une radio en avance la refuse, et l'onglet Radio indique de combien.
- Bluetooth : avec le patch `0002`, Paramètres › Veille (ou l'onglet Radio) peut couper le Bluetooth
  de la radio pendant la veille profonde : le téléphone lâche la radio et sa batterie dure plus
  longtemps. Il se rallume au réveil (et chaque fois que le TomTom le trouve éteint hors veille). Rien
  n'est enregistré dans la radio : elle démarre toujours Bluetooth allumé, et le rallume d'elle-même
  12 h après `set ble off`, au cas où le TomTom aurait disparu. Le patch ajoute aussi `start dfu` : la
  radio redémarre dans le mode OTA Bluetooth de son bootloader, pour la mettre à jour avec le
  `firmware.zip` de la compilation (nRF DFU ou nRF Connect).
- État et télémétrie d'un répéteur, d'un salon ou d'un capteur (appui long dessus, puis « État et
  télémétrie ») : le TomTom se connecte (mot de passe vide = invité sur un répéteur ; sinon il le
  demande, et le garde dans `/mnt/flash/tt-mesh-ui.logins`), puis demande l'état (batterie, durée de
  marche, bruit de fond, dernier signal, paquets, temps d'antenne, doublons) et les mesures Cayenne
  LPP (tension, température, humidité, pression, position…). Un invité n'a que les mesures de base.
- Carte : les nœuds de la liste de contacts de la radio dont l'annonce contient une position sont
  affichés sur la Carte. Un nœud qui ne partage pas sa position, ou que la radio n'a pas gardé en
  contact, n'y est pas.
- Rien d'autre ne doit écrire sur l'UART0 (ni le noyau, ni `/etc/rc`) : voir `patches/kernel/0002`.
- Test sans radio : `python3 tools/fake_radio.py &` puis le simulateur (voir
  [development.fr.md](development.fr.md)).
