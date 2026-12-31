[English](messaging.md) · **Français**

# Messages MeshCore

[MeshCore](https://github.com/meshcore-dev/MeshCore) transporte de courts messages par radio LoRa, de nœud en nœud, sans
réseau téléphonique ni internet. Le TomTom sert d'écran et de clavier ; une petite [radio compagnon](meshcore.fr.md)
câblée à l'intérieur s'occupe du reste.

<p align="center">
  <img src="images/fr/mesh-chats.png" width="49%" alt="Discussions">
  <img src="images/fr/mesh-chat.png" width="49%" alt="Un canal">
</p>

L'appli a quatre onglets : **Discussions**, **Contacts**, **Relais** et **Radio**. Un point vert sur le dernier indique
que la radio est connectée.

## Lire et écrire

Toucher une discussion pour l'ouvrir. Sous chaque message : l'heure, le nombre de sauts, le signal et la région. Un
trait bleu marque le début des nouveaux messages, et remonter charge les plus anciens.

<p align="center">
  <img src="images/fr/mesh-unread.png" width="49%" alt="Le début des nouveaux messages">
  <img src="images/fr/mesh-keyboard.png" width="49%" alt="Clavier">
</p>

Ce que deviennent vos propres messages :

| Marque | Canal | Message privé |
|---|---|---|
| ✓ envoyé | la radio l'a émis | en attente de la réponse du destinataire |
| répété 3× | trois répéteurs ont été entendus en train de le relayer | |
| ✓✓ reçu | | reçu, avec le temps que cela a pris |
| ⚠ | échec, ou jamais répété | non reçu après 3 essais |

Pour répondre à quelqu'un dans un canal, **toucher son message** : le texte commence par son nom, et cette personne est
prévenue.

### Le clavier

<p align="center">
  <img src="images/fr/mesh-accents.png" width="49%" alt="Accents, par un appui long">
  <img src="images/fr/mesh-emoji.png" width="49%" alt="Emojis">
</p>

- **Appui long** sur une lettre : ses accents. Glisser jusqu'au bon et relâcher.
- **😀** : emojis, par catégorie. **💬** : messages rapides. **123** : chiffres et signes.
- Les majuscules viennent toutes seules en début de phrase. Double appui sur ⇧ : verrouillage.
- AZERTY en français, QWERTY en anglais.

<p align="center">
  <img src="images/fr/mesh-quick.png" width="60%" alt="Messages rapides">
</p>

Un message contient 160 octets, un peu moins dans un canal. Une lettre accentuée compte pour deux, un emoji pour quatre
ou plus.

## Canaux

En bas de la liste, **Rejoindre un canal #…** ajoute un canal public à partir de son nom : tous ceux qui tapent le même
nom sont dans le même canal. Les **canaux privés** s'ajoutent depuis l'appli du téléphone, connectée à la même radio en
Bluetooth.

La roue dentée en haut d'un canal ouvre sa page : région, nombre de messages gardés, et « Quitter ce canal ».

<p align="center">
  <img src="images/fr/mesh-search.png" width="49%" alt="Recherche">
  <img src="images/fr/mesh-contacts.png" width="49%" alt="Contacts">
</p>

Le champ de **recherche** filtre les discussions, les contacts et les relais par leur nom.

## Contacts et relais

Les contacts apparaissent quand leur *annonce* est reçue. Toucher un contact pour lui écrire ; **appui long** pour les
détails.

<p align="center">
  <img src="images/fr/mesh-repeaters.png" width="49%" alt="Relais">
  <img src="images/fr/mesh-node.png" width="49%" alt="Détails d'un nœud">
</p>

**Relais à portée** appelle les répéteurs qui vous entendent en direct, sans inonder le réseau, et montre la qualité de
réception de chacun. Pratique pour choisir où mettre l'antenne.

La page de **détails** donne la distance et la direction, « Voir sur la carte », et « Réinitialiser le chemin » quand
les messages à quelqu'un ne passent plus.

### État et télémétrie

<p align="center">
  <img src="images/fr/mesh-telemetry.png" width="60%" alt="État et télémétrie">
</p>

Depuis les détails d'un répéteur, d'un salon ou d'un capteur : batterie, durée de marche, bruit, signal, trafic, et ses
mesures (température, humidité, position…). Un répéteur répond en général à un invité ; sinon, le TomTom demande le mot
de passe et le retient.

## Régions

Une région limite la distance que parcourent vos messages : seuls les répéteurs qui la connaissent les relaient. Sans
région, ils partent sur tout le réseau.

<p align="center">
  <img src="images/fr/mesh-regions.png" width="49%" alt="Régions">
  <img src="images/fr/mesh-radio.png" width="49%" alt="Onglet Radio">
</p>

La région se choisit pour la radio (onglet Radio), ou canal par canal (roue dentée en haut du canal). **Découvrir les
régions** demande aux relais joignables en direct lesquelles ils connaissent.

## L'onglet Radio

- **Nom** : celui que voient les autres.
- **Annonces** : à tout le réseau ou aux seuls voisins, avec ou sans la position GPS. Sans annonce, personne ne sait que
  vous êtes là.
- **Puissance d'émission**, fréquence et modulation. Ces deux dernières se règlent depuis l'appli du téléphone.
- **Bluetooth de la radio** : code PIN, et coupure en veille profonde pour ménager sa batterie (avec
  [notre patch](meshcore.fr.md#firmware)).
- **Son** pour les messages privés et les réponses.
- **Horloge radio** : réglée par le GPS du TomTom. « En avance » veut dire que la radio refuse de revenir en arrière, ce
  qui est normal pour MeshCore ; tout rentre dans l'ordre quand l'heure réelle la rattrape.

## Vos nœuds sur la carte

<p align="center">
  <img src="images/fr/map-nodes.png" width="60%" alt="Nœuds MeshCore sur la carte">
</p>

Les nœuds qui partagent leur position sont sur la [Carte](user-guide.fr.md#carte). Un nœud absent ne la partage pas, ou
n'est pas dans les contacts de la radio.

## Ce qui est gardé

Les 6000 derniers messages restent sur la carte (`tt-mesh-ui/meshcore/messages.txt`), en texte clair. Après une veille
profonde, les messages reçus entre-temps par la radio arrivent d'un coup.
