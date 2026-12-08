<img src="docs/banniere.png" alt="Fracas : des visuels réactifs au son pour OBS" width="100%">

# Fracas

Des visuels qui réagissent au son dans OBS, faits pour les sets de DJ. Tu poses un filtre sur ta scène, tu choisis ta source audio, et les effets tapent avec la musique. Ça tourne en direct, dans OBS.

**[⬇ Télécharger Fracas](https://github.com/flrnce-me/fracas-obs/releases/latest)** : gratuit, pour Windows, macOS et Linux.

<p>
  <img src="docs/captures/fil-fissures.jpg" alt="Le fil et les fissures sur une forêt en feu" width="100%">
</p>
<p>
  <img src="docs/captures/cercle.jpg" alt="Le cercle hurlant" width="49%">
  <img src="docs/captures/eclairs-rayons.jpg" alt="Éclairs et rayons" width="49%">
  <img src="docs/captures/fil.jpg" alt="Le fil" width="49%">
  <img src="docs/captures/fissures.jpg" alt="Fissures et cendres" width="49%">
</p>

*Les effets sont posés sur les visuels d'un de mes sets. Ces fonds, la petite étoile et le sceau discret de la première image ne sont pas fournis avec Fracas.*

[English version](README.md)

⚠️ **Attention aux flashs.** Certains effets flashent et bougent vite. Si tu diffuses à un public, garde en tête que ça peut poser problème aux personnes sujettes à l'épilepsie photosensible.

## Ce qu'il y a dedans

**Les formes**

- **Fil** : un oscilloscope déchiré. Tu peux couper la déchirure si tu le veux entier.
- **Câble** : un fil tressé, la basse le tord.
- **Scanner** : un fil le long des bords de l'écran. Tu choisis lesquels.
- **Cercle hurlant** : l'onde du son enroulée en cercle.
- **Barres de LED** : des vumètres sur les côtés, qui s'allument depuis le centre, le haut ou le bas.
- **Cendres** : du vent, des rafales, un feu qui monte peu à peu.
- **Éclairs** : ils arrivent par les bords.
- **Rayons** : ils partent du centre sur les kicks.
- **Fissures** : la vitre casse sur les drops.

**Les effets sur l'image**

- **Brûlure** : des traînées.
- **Datamosh** : l'image bave sur elle-même.
- **Impacts** : zooms secs et déchirures.
- **Corruption** : des bandes de glitch.

N'allume pas tout en même temps. C'est moche et on ne voit plus rien de ta scène. Deux ou trois effets à la fois, ça marche bien mieux, et tu peux en changer entre les morceaux.

## Installation

Prends le téléchargement de ton système sur [la page Releases](https://github.com/flrnce-me/fracas-obs/releases/latest).

- **Windows** : ferme OBS, puis lance `fracas-obs-…-windows-x64-installer.exe`. Il met tout au bon endroit et se désinstalle depuis « Applications installées ».
    Windows affiche « Windows a protégé votre ordinateur » ? C'est normal, il n'est pas signé (un certificat coûte cher, et Fracas est gratuit). Clique sur « Informations complémentaires », puis « Exécuter quand même ». Si tu veux vérifier ton téléchargement, son empreinte SHA-256 est écrite sur la page de la release.
- **macOS** (puces Apple et Intel) : ferme OBS, puis ouvre `fracas-obs-…-macos-universal.pkg`. Il te faut **OBS 33 ou plus récent** : sous macOS 27, OBS 32 plante tout seul, avec ou sans Fracas.
    macOS dit qu'Apple ne peut pas vérifier l'absence de logiciel malveillant ? C'est normal aussi, il n'est pas signé. Clique sur « OK », puis va dans Réglages Système > Confidentialité et sécurité, descends et clique sur « Ouvrir quand même ».
- **Ubuntu, Debian, Mint** : installe le paquet `.deb`.
- **Tous les autres Linux** (Arch, CachyOS, Fedora, openSUSE…) : prends l'archive `linux-x86_64.tar.gz` et copie le dossier `fracas-obs` qu'elle contient dans `~/.config/obs-studio/plugins/`. Le pas-à-pas est dans l'archive, en anglais et en français. Il te faut OBS 32 ou plus récent.

OBS en Flatpak (depuis Flathub) n'est pas pris en charge dans cette version : il ne voit pas le plugin.

Puis relance OBS.

Fracas est testé avec OBS 33 sous Windows, sous CachyOS et sur un MacBook M1. Les versions plus anciennes d'OBS n'ont pas encore été testées : si ça coince, dis-le-moi dans les Issues.

## Comment s'en servir

1. Clic droit sur ta scène ou ta source, puis **Filtres**.
2. Ajoute le filtre d'effet **Fracas**.
3. Dans **Source audio**, choisis le son auquel les effets réagissent : ton logiciel de DJ, le son du bureau, un micro...
4. Choisis un **Préréglage** pour ton style, puis change ce que tu veux. Un préréglage ne bloque rien.
5. Tu aimes ce que ça donne ? Donne un nom à tes réglages et enregistre-les comme **profil**. Ils apparaissent dans le menu des préréglages, pour tous tes filtres. Le menu ne remet rien à zéro tout seul : pour réappliquer le même préréglage après avoir retouché, repasse par « personnalisé ».

## Les réglages qui comptent

La case allume un effet, la flèche à côté déplie ses réglages.

- **Intensité**, sur chaque effet : rend cet effet plus fort ou plus faible sans toucher aux autres.
- **Fréquence**, sur les éclairs, les rayons et les fissures : leur fréquence de déclenchement. Les éclairs ont une limite ferme, jamais plus d'un toutes les 0,7 seconde.
- **Nervosité** : à 0, c'est large et doux, bien pour la house. À 10, c'est fin et sec sur chaque kick, bien pour le hardcore.
- **Recul de l'image** et **Voile lumineux** : baisse-les si ton image ou ton avatar se perd derrière les effets.
- **Réagir aussi aux caisses claires** : à cocher pour la bass music. La basse couvre souvent le kick, et sans ça les effets réagissent à peine.
- **Couleur tirée de l'image** : les formes prennent la couleur de la lumière de ton image. Ou décoche et choisis la tienne.
- **Décalage audio** : si les effets tapent avant que tu entendes le son, monte-le.

Il y a aussi un raccourci **drop maintenant** dans Paramètres > Raccourcis, rangé sous la source qui porte le filtre. Pratique quand tu sais qu'un drop arrive et que tu le veux pile dessus.

## Bon à savoir

- **Plusieurs scènes** : pour changer d'effets pendant un set, fais une scène par ambiance, chacune avec son filtre. Garde ta source audio dans toutes les scènes, ou utilise un périphérique audio global d'OBS. Sinon, l'analyse s'arrête quand la scène qui porte le son n'est pas affichée.
- **Un son faible, ça passe** : si ta source arrive bas, l'analyse la remonte toute seule. Ça ne change que ce que les effets entendent, pas ce qui part sur ton stream.
- **Flashs** : éclairs et rayons confondus, jamais plus de trois par seconde.
- **Linux, carte NVIDIA, Wayland** : si OBS se ferme quand tu ouvres un projecteur plein écran, ça ne vient pas de Fracas, c'est un souci connu du pilote. Lance OBS avec `__NV_DISABLE_EXPLICIT_SYNC=1 obs`.
- **Performance** : environ 1 ms par image avec tous les effets allumés, mesuré à 60 i/s sur une RTX 3060. Sur un MacBook M1, ça tourne bien en 1080p à 60 i/s. Chez toi, ça peut varier : si des images sautent, coupe un ou deux effets.

## Ce que cette version ne fait pas

Elle ne choisit pas les effets à ta place pendant le set : tu les allumes toi-même, ou tu changes de scène. Pas de logo ni de symboles non plus pour l'instant.

## Le compiler toi-même

Le plugin est construit sur le modèle officiel des plugins OBS, il te faut donc CMake, Qt 6, les fichiers de développement d'OBS et les outils de compilation habituels de ton système.

```bash
cmake --preset ubuntu-x86_64
cmake --build --preset ubuntu-x86_64
```

Le préréglage s'appelle `ubuntu`, mais il marche aussi sur CachyOS. Le plugin arrive dans `build_x86_64/rundir/RelWithDebInfo/`. Sous Windows, utilise le préréglage `windows-x64` avec Visual Studio 2022. Sous macOS, le préréglage `macos` avec Xcode.

## Licence

GPL-2.0-or-later, voir [LICENSE](LICENSE). Fait par [FLRNCE](https://flrnce.me/).
