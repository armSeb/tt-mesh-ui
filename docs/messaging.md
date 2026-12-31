**English** · [Français](messaging.fr.md)

# MeshCore messages

[MeshCore](https://github.com/meshcore-dev/MeshCore) carries short messages by LoRa radio, from node to node, with no
phone network and no internet. The TomTom is the screen and keyboard; a small [companion radio](meshcore.md) wired
inside it does the talking.

<p align="center">
  <img src="images/en/mesh-chats.png" width="49%" alt="Chats">
  <img src="images/en/mesh-chat.png" width="49%" alt="A channel">
</p>

The app has four tabs: **Chats**, **Contacts**, **Relays** and **Radio**. A green dot on the last one means that the
radio is connected.

## Reading and writing

Touch a chat to open it. Under each message: the time, the number of hops, the signal and the region. A blue line
marks where the new messages begin, and scrolling up loads the older ones.

<p align="center">
  <img src="images/en/mesh-unread.png" width="49%" alt="Where the new messages begin">
  <img src="images/en/mesh-keyboard.png" width="49%" alt="Keyboard">
</p>

What became of your own messages:

| Mark | Channel | Private message |
|---|---|---|
| ✓ sent | the radio sent it | waiting for the answer of the recipient |
| repeated 3× | three repeaters were heard passing it on | |
| ✓✓ delivered | | received, with the time it took |
| ⚠ | failed, or never repeated | not received after 3 tries |

To answer someone in a channel, **touch their message**: the text starts with their name, and they are notified.

### The keyboard

<p align="center">
  <img src="images/en/mesh-accents.png" width="49%" alt="Accents, with a long press">
  <img src="images/en/mesh-emoji.png" width="49%" alt="Emoji">
</p>

- **Long press** on a letter: its accents. Slide to the one you want and let go.
- **😀**: emoji, by category. **💬**: quick messages. **123**: digits and signs.
- Capitals come by themselves at the start of a sentence. Double touch on ⇧: caps lock.
- QWERTY in English, AZERTY in French.

<p align="center">
  <img src="images/en/mesh-quick.png" width="60%" alt="Quick messages">
</p>

A message holds 160 bytes, a little less in a channel. An accented letter counts for two, an emoji for four or more.

## Channels

At the bottom of the list, **Join a #channel…** adds a public channel from its name: everyone who types the same name
is in the same channel. **Private channels** are added from the phone app, connected to the same radio over Bluetooth.

The gear at the top of a channel opens its page: region, number of messages kept, and "Leave this channel".

<p align="center">
  <img src="images/en/mesh-search.png" width="49%" alt="Search">
  <img src="images/en/mesh-contacts.png" width="49%" alt="Contacts">
</p>

The **search** field filters the chats, contacts and repeaters by name.

## Contacts and repeaters

Contacts show up when their *advert* is received. Touch a contact to write to them; **touch and hold** for the details.

<p align="center">
  <img src="images/en/mesh-repeaters.png" width="49%" alt="Repeaters">
  <img src="images/en/mesh-node.png" width="49%" alt="Details of a node">
</p>

**Repeaters in range** calls the repeaters that hear you directly, without flooding the network, and shows how well each
one receives. Handy to choose where to put the antenna.

The **details** page gives the distance and direction, "Show on the map", and "Reset the path" when messages to
someone no longer get through.

### Status and telemetry

<p align="center">
  <img src="images/en/mesh-telemetry.png" width="60%" alt="Status and telemetry">
</p>

From the details of a repeater, a room server or a sensor: battery, uptime, noise, signal, traffic, and its readings
(temperature, humidity, position…). A repeater usually answers a guest; otherwise the TomTom asks for the password and
remembers it.

## Regions

A region limits how far your messages travel: only the repeaters that know it pass them on. Without a region, they go
over the whole network.

<p align="center">
  <img src="images/en/mesh-regions.png" width="49%" alt="Regions">
  <img src="images/en/mesh-radio.png" width="49%" alt="Radio tab">
</p>

The region is chosen for the radio (Radio tab), or channel by channel (gear at the top of the channel). **Discover
regions** asks the repeaters in direct reach which ones they know.

## The Radio tab

- **Name**: the one others see.
- **Adverts**: to the whole network or to neighbours only, with or without the GPS position. Without an advert, nobody
  knows you are there.
- **Transmit power**, frequency and modulation. The last two are set from the phone app.
- **Radio Bluetooth**: PIN code, and whether it goes off during deep sleep to save its battery (with
  [our patch](meshcore.md#firmware)).
- **Sound** for private messages and replies.
- **Radio clock**: set by the TomTom's GPS. "Ahead" means that the radio refuses to go back in time, which is
  normal for MeshCore; it settles once the real time catches up.

## Your nodes on the map

<p align="center">
  <img src="images/en/map-nodes.png" width="60%" alt="MeshCore nodes on the map">
</p>

Nodes that share their position are on the [Map](user-guide.md#map). One that is missing does not share it, or is not
among the radio's contacts.

## What is kept

The last 6000 messages stay on the card (`tt-mesh-ui/meshcore/messages.txt`), in plain text. After deep sleep, the
messages that the radio received meanwhile arrive in one go.
