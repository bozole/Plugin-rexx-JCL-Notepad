# Plugin-rexx-JCL-Notepad

Plugin Notepad++ pour le développement mainframe z/OS : **coloration syntaxique
identique à ISPF/HILITE** (TSO) pour **JCL et REXX**, **auto-complétion**,
rendu **terminal 3270** (fond noir, palette ISPF), et **envoi direct du fichier
courant vers un PDS z/OS** (FTPS, raccourci Ctrl+Alt+Z, bouton de barre
d'outils).

Développé en collaboration avec Mistral AI (Vibe) : le lexing fidèle aux
captures d'écran réelles de HILITE et le socle du transfert FTPS proviennent
d'une itération étroite entre l'auteur du dépôt et l'assistant IA, chaque
règle de coloration ayant été validée directement sur un système z/OS.

**Licence** : MIT (voir [LICENSE](LICENSE)) — utilisation, modification et
redistribution libres, à vos risques et périls ; la citation du copyright est
la seule obligation.

# Notepad++ JCL / REXX — coloration syntaxique type ISPF (z/OS)

Deux livrables complémentaires pour retrouver dans Notepad++ la coloration
syntaxique de JCL et de REXX telle qu'elle apparaît sous z/OS en TSO/ISPF
(commande `HILITE` de l'éditeur ISPF) :

1. **`udl/`** — deux fichiers UDL (User Defined Language) importables
   directement, sans compilation : environ 80 % de fidélité.
2. **`plugin/`** — un vrai plugin C++ Notepad++ basé sur un *lexer conteneur*
   Scintilla, qui interprète la **structure** des instructions comme ISPF :
   fidélité maximale.

Les deux peuvent coexister ; le plugin est prioritaire s'il est actif.

---

## 1. Installation rapide : les UDL (aucune compilation)

Dans Notepad++ : `Langage` → `Langage défini par l'utilisateur` → `Définir…`
→ `Importer…`, puis choisir :

- `udl/JCL-ISPF.xml` — associe les extensions `jcl`, `jcls`, `proc`
- `udl/REXX-ISPF.xml` — associe les extensions `rexx`, `rex`, `exec`

Redémarrez Notepad++ (ou rouvrez les fichiers) : les extensions reconnues sont
colorées automatiquement ; sinon, sélectionnez le langage dans le menu
`Langage` en bas de la liste.

Le format des XML suit celui des UDL officiels du dépôt
`notepad-plus-plus/userDefinedLanguages` (références : `JCL_byThomasAglassinger.xml`,
`REXX_TSOE_byMadan.xml`). **Si l'import échoue** malgré tout : ouvrez `Langage → Définir…`, recréez/ajustez les listes de mots à
la main ; les listes de ce dépôt servent alors de référence. Les couleurs sont
modifiables dans le même dialogue (onglets « Mots-clés », « Commentaires », etc.).

### Ce que l'UDL ne peut pas faire (limites structurelles du système UDL)

- pas de règles **par colonne** (nom en col. 3–10, verbe en col. 12+, opérandes
  en col. 16+, marqueur de continuation en col. 72) ;
- pas de **grisement des données instream** après `DD *` / `DD DATA` jusqu'à la
  carte `/*` ;
- pas de suivi des **chaînes non terminées** sur les cartes de continuation.

C'est précisément ce que résout le plugin.

---

## 2. Le plugin (fidélité ISPF, lexer conteneur)

### Architecture

Le plugin sélectionne le *lexer conteneur* de Scintilla
(`SCI_SETILEXER` avec un pointeur nul, comme le font TortoiseGit et
Notepad++ lui-même pour ses lexers internes). Scintilla appelle alors le
plugin via `SCN_STYLENEEDED`, et le plugin applique ses propres machines à
états ligne par ligne :

| Mécanisme | JCL | REXX |
|---|---|---|
| État inter-lignes (`SCI_GETLINESTATE`/`SETLINESTATE`) | données instream après `DD *`/`DD DATA` jusqu'à `/*` ; chaîne entre guillemets poursuivie sur la carte de continuation | profondeur d'imbrication des commentaires `/* … */` |
| Cartes | `//*` commentaire ; `/*` carte délimiteur/JES = commentaire ; `//` instruction (nom, verbe, opérandes) ; carte de continuation | clauses, chaînes `'`/`"` avec dédoublement, verbes, fonctions intégrées, services ISPF, commandes TSO, variables système (`RC`, `SIGL`, `SYS…`), tiges (`tab.`) |
| Paramètres | tout `MOT=` stylé comme paramètre ; valeur de `PGM=` stylée à part | — |

Parce que Notepad++ réassocie son propre lexer à chaque changement d'onglet,
le plugin **réapplique la coloration sur `NPPN_BUFFERACTIVATED`** : soit
l'application manuelle enregistrée pour ce buffer, soit la détection par
extension (`.jcl .jcls .proc` → JCL ; `.rexx .rex .exec` → REXX).

### Compilation

Sous Windows, au choix :

**MSVC (Visual Studio 2022, « Desktop development with C++ ») :**

```bat
cd plugin
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

**mingw-w64 (MSYS2) :**

```bat
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake
cd plugin
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build
```

**w64devkit (le plus simple, pas d'installation) :**

1. Double-cliquer sur `w64devkit-x64-2.11.0.7z.exe` : c'est une archive auto-extractible. Choisir une destination simple, par exemple `C:\w64devkit`.
2. Lancer `C:\w64devkit\w64devkit.exe` : une invite de commandes (sh) s'ouvre, avec le compilateur déjà configuré.
3. Se placer dans le dossier du dépôt (adapter le chemin), puis compiler :

```sh
cd /c/Users/votre-nom/Documents/Plugin-rexx-JCL-Notepad/plugin
sh build-mingw.sh
```

Dans le shell w64devkit, `C:\...` s'écrit `/c/...`. Le fichier `JclRexxIspf.dll` est créé dans `plugin\`.

La DLL résultante (`JclRexxIspf.dll`) s'installe dans :

```
C:\Program Files\Notepad++\plugins\JclRexxIspf\JclRexxIspf.dll
```

(le sous-dossier doit porter le même nom que la DLL). Redémarrer Notepad++.

### Menu du plugin

- **Coloration JCL (ISPF)** / **Coloration REXX (ISPF)** : applique la
  coloration au document courant (et la mémorise pour ce buffer).
- **Réappliquer** : force une recoloration complète.
- **Désactiver** : retire la coloration du document courant (pour retrouver le
  lexer habituel, rouvrez le fichier ou changez de langue dans le menu Langage).
- **Diagnostic** : affiche le chemin du fichier courant et le mode détecté
  (utile si l'auto-détection semble ne pas fonctionner ; le fichier doit être
  enregistré pour avoir un chemin).
- **À propos** (indique la version du plugin, ex. 1.1).

### Palette (fond blanc, lisible comme le schéma ISPF sur fond noir)

| Élément | ISPF (3270, fond noir) | Plugin (fond blanc) |
|---|---|---|
| Texte normal / identifiants | blanc (turquoise) | noir |
| Verbes d'instruction (JCL) / mots-clés REXX | blanc, attribut surligné | **bleu marine, gras** |
| Commentaires (`//*`, `/* … */`) | vert | **vert, italique** |
| Chaînes `'…'`, `"…"` | jaune | olive (jaune foncé) |
| Nombres | turquoise | sarcelle |
| `&symboliques`, `RC/SIGL/SYS…`, tiges | blanc | **bordeaux, gras** |
| Programmes `PGM=`, services ISPF, fonctions REXX | blanc | violet |
| Données instream (`DD *` … `/*`) | blanc | gris, italique |

Les couleurs sont définies dans `plugin/src/JclRexxLexer.cpp`
(constantes `C_*`, format Scintilla `0x00BBGGRR`) et dans les XML UDL.

---

## 2bis. Version 2 : environnement mainframe 3270 (fond noir, ISPF HILITE, auto-complétion)

### UDL v2 et palette du plugin

- `udl/JCL-ISPF-v2.xml` / `udl/REXX-ISPF-v2.xml` : mêmes définitions que v1,
  palette relevée sur un **vrai terminal 3270** (TSO/ISPF, HILITE actif —
  captures REXX et JCL fournies par l'utilisateur) : fond noir, texte standard
  **vert**, instructions, built-ins et verbes JCL **rouge**, chaînes **blanc**,
  commentaires **turquoise**, opérateurs (= > + : , parens) **jaune**,
  **données instream JCL en bleu** (#8080FF), `/*` de fin d'instream en vert,
  JCL conditionnel : `IF`/`THEN`/`ELSE`/`ELSEIF`/`ENDIF` tous **rouge**
  (calibration v2.7 sur captures z/OS). Variables symboliques JCL : le `&` est
  **jaune** (ponctuation) et le nom **vert** — jamais rose.
- **Champ commentaire JCL (règle confirmée z/OS, v2.9/v2.10)** : à partir du
  début du champ opérandes (ex. `PGM=nom`), le **premier blanc** de la ligne —
  même collé après le `=` de `PGM=` — fait passer **tout le reste de la ligne**
  en **turquoise** (un ou plusieurs blancs ; des blancs seuls en fin de ligne
  ne déclenchent rien). Uniquement la ligne courante : la suivante repart en
  mode normal. Le mot `COMMENT` n'est pas une instruction JCL (rien dans la
  doc IBM) : dans la capture Ex1, c'était simplement un texte de champ
  commentaire comme un autre. La règle est **identique sur toutes les cartes**
  JOB, EXEC, DD, SET… (confirmé z/OS).
- **Cartes IF/ELSEIF (précision v2.10, confirmé z/OS)** : les blancs — en
  nombre quelconque — entre la condition et `THEN` sont **tolérés** et ne
  déclenchent pas le commentaire ; `THEN` reste rouge. Après `THEN`, la règle
  générale s'applique (premier blanc → commentaire).
- **Opérateurs des conditions IF (v2.11, liste confirmée z/OS)** : tous en
  **jaune** — `<` `>` `<>` `!` `=` `>=` `<=` `=<` `*` `/` `//` `%` `==` `&`
  `\` `&&` — avec correspondance du plus long d'abord (`<>`, `>=`, `<=`,
  `==`, `=<`, `//` avant les caractères simples).
- **Fin d'instream sans DLM (v2.7)** : le bloc instream après `DD *` se termine
  non seulement à la carte `/*`, mais aussi à toute carte `//` (capture Ex1 :
  `//SYSUT2 DD SYSOUT=A` est re-colorée en JCL normal).
- **DLM= (v2.7)** : `//SYSIN DD DATA,DLM=xx` ouvre un bloc instream à
  délimiteur personnalisé : **toutes** les lignes jusqu'à la ligne égale à `xx`
  sont bleues (même un pseudo-JCL `//...` ou un `/*` — sur `DD DATA`, `/*` est
  une donnée, pas un délimiteur) ; après la carte délimiteur, la coloration JCL
  normale reprend.
- Le **plugin v2.12** applique la même palette (voir « à propos » : « Version du
  plugin : 2.12 »).
- **Coloration en temps réel** : le plugin recolore à chaque frappe/collage/
  suppression via `SCN_MODIFIED` (plus de délai jusqu'à l'appui sur Entrée).
- **Chaîne non refermée** : en REXX, un guillemet laissé ouvert maintient la
  couleur « chaîne » sur toutes les lignes suivantes jusqu'au délimiteur
  refermant — c'est le signal visuel d'erreur de syntaxe ; dès que la chaîne est
  fermée, la coloration normale reprend.
- **Sélection de texte (v2.12)** : le fond de sélection, trop clair dans le
  thème sur fond noir, est foncé en **#404040** (`SC_ELEMENT_SELECTION_BACK`,
  élément 11 — vérifié dans Scintilla.h de N++) ; la sélection inactive passe
  en **#303030** (élément 17). Le texte sélectionné garde sa couleur de style
  (vert, blanc, turquoise…) et redevient lisible. Ces couleurs sont **rendues
  au thème Notepad++** (`SCI_RESETELEMENTCOLOUR`) quand on quitte un buffer
  JCL/REXX ou via « Désactiver ».
- **Curseur** : blanc, largeur 2 px, réappliqué à chaque mise à jour de
  l'éditeur ; la ligne courante garde le fond noir (identique au reste).
- Les v1 restent disponibles (fond blanc) ; si vous passez en v2, **supprimez
  les entrées v1** dans Langue → Définir… pour éviter deux définitions sur les
  mêmes extensions.

### Aspect 3270 complet (recommandé)

1. Installez la police libre [3270font](https://github.com/rbanffy/3270font)
   (fichier `3270 Nerd Font`/`3270-Regular.ttf` : clic droit → Installer).
2. Réglages → Style Configurator → **Global Styles → Global override** :
   couleur de fond `000000`, couleur de police `C0C0C0`, police `3270`, taille 12.
3. Réglages → Style Configurator → **Global Styles → Current line background** :
   fond `000000` (noir, comme souhaité en v2) — le plugin force de toute façon
   cette couleur quand il est actif.
4. Préférences → Gestion des couleurs/Assombrissement : activez le **Dark Mode**
   de Notepad++ pour les menus (facultatif).

### Auto-complétion

Fichiers fournis dans `autoCompletion/` (REXX : 45 instructions + 67 fonctions
avec signatures ; JCL : instructions, paramètres, statuts DISP, utilitaires,
DDnames). Installation :

- portable : `<dossier npp>\autoCompletion\`
- installé : `C:\Program Files\Notepad++\autoCompletion\`

Copier les 4 XML, redémarrer, puis Préférences → Sauvegarde/Auto-complétion →
cocher « Activer l'auto-complétion sur chaque entrée » (2 = 2 caractères
recommandé). Les noms `language="..."` correspondent aux noms des UDL v1 et v2.

## 3bis. Transfert du fichier courant vers un PDS z/OS (v2.14)

Trois moyens de lancer le transfert :

- le menu **Plugins > JCL/REXX ISPF > « Envoyer vers z/OS... »** ;
- le **bouton de barre d'outils** (icône flèche bleu nuit, à côté des boutons
  enregistrer/imprimer — variante claire et mode sombre) ;
- le **raccourci clavier Ctrl+Alt+Z** (modifiable dans Paramètres > Carte des
  raccourcis > Plugin commands).

Ensuite :

1. Le fichier courant est **sauvegardé automatiquement** (`NPPM_SAVECURRENTFILE`,
   NPPMSG+38 — vérifié dans `Notepad_plus_msgs.h`) ;
2. Une fenêtre de saisie s'ouvre (construite par `CreateWindowExW`, centrée sur
   Notepad++, navigation Tab/Entrée/Échap prise en charge) : **Hôte z/OS,
   Nom d'utilisateur, PDS cible, Nom membre, Mot de passe** — pré-remplie avec
   le **dernier emplacement utilisé** (mémorisé dans
   `%APPDATA%\JclRexxIspf\transfert.ini` ; le membre est proposé depuis le nom
   du fichier, en majuscules, tronqué à 8 caractères, caractères invalides
   retirés) ;
3. « Transférer » lance le script **`zos/Transfert-Zos.ps1`** dans une console
   PowerShell visible (progression, alertes LRECL > 80 et caractères non
   convertibles, vérification/création du PDS) ;
4. Le **mot de passe n'est jamais mémorisé ni passé en ligne de commande** :
   il transite par la variable d'environnement `ZOS_PASS`, lue puis supprimée
   par le script ; hors plugin, il est saisi à la volée (`Read-Host`).

**Diagnostic** : chaque étape (identification du fichier, sauvegarde,
ouverture/fermeture de la fenêtre, recherche du script, lancement de
PowerShell) est tracée dans `%APPDATA%\JclRexxIspf\transfert.log` — en cas de
comportement inattendu, ce journal montre la dernière étape réussie.

Le script (socle fourni et validé par l'utilisateur, adapté au plugin) :

- FTPS explicite via **`curl.exe`** (`--ssl-reqd`, TLS 1.2 minimum, netrc
  temporaire protégé par ACL et supprimé en `finally` même en cas d'erreur
  ou d'interruption) ;
- **durcissement TLS optionnel** : passez l'empreinte SHA256 de la clé
  publique du serveur (`-ZosPin` ou variable d'environnement `ZOS_PIN`) pour
  que curl **identifie cryptographiquement le serveur**, en complément de
  `-k` (procédure de calcul documentée en tête du script). NB : sous Windows,
  curl utilise schannel et l'empreinte **s'ajoute** à la vérification
  classique, elle ne la remplace pas — pour une vérification complète sans
  `-k`, exportez le certificat racine présenté par le serveur depuis une
  poignée de main (`openssl s_client -showcerts`) et installez-le par
  utilisateur (`certutil -user -addstore Root racine.cer`), avec l'accord de
  votre équipe sécurité ;
- vérification de l'existence du PDS et **création à la demande**
  (`SITE DSNTYPE=LIBRARY|PDS RECFM= LRECL= BLKSIZE= TRACKS=...` + `MKD`) ;
- conversion **UTF-8 → ISO-8859-15 → EBCDIC IBM-1147**
  (`SITE SBDATACONN=(IBM-1147,ISO8859-15)`, `SITE ENCODING=SBCS`) ;
- validation **anti-injection** des noms de PDS et sanitisation des noms de
  membres (A-Z 0-9 # $ @, 8 caractères max) avant insertion dans les
  commandes FTP ;
- nom de membre = nom de fichier en majuscules, 8 caractères max.

**Installation** : copiez `zos/Transfert-Zos.ps1` **à côté de `JclRexxIspf.dll`**
(`plugins\JclRexxIspf\`) ou dans `%APPDATA%\JclRexxIspf\`. Éditez la valeur
par défaut de `$ZosHost` en tête de script (ou saisissez l'hôte dans la
fenêtre du plugin — elle est mémorisée). `curl.exe` est présent d'origine sur
Windows 10 1803+.

## 3. Points de vigilance

- **`SCI_SETILEXER = 4033`** (Scintilla 5) : valeur vérifiée directement dans
  `scintilla/include/Scintilla.h` du dépôt notepad-plus-plus master (ligne
  1243). *Avertissement historique* : avant la v2.5, le plugin envoyait 4003
  (message supprimé de Scintilla 5, donc sans effet) — la coloration
  fonctionnait uniquement grâce aux replis `SCN_UPDATEUI`/`SCN_MODIFIED`.
  La possession du lexer est sûre : Scintilla fait `instance.reset()`
  (`unique_ptr`) sur l'ILexer5 passé par N++, qui ne conserve aucune référence.
- **Couleurs d'éléments = colouralpha (RGBA)** : `SCI_SETELEMENTCOLOUR` prend
  une couleur RGBA dont l'octet haut est l'alpha (`Editor.cxx` :
  `ColourRGBA(lParam)`) — le plugin passe désormais alpha 0xFF (opaque). Le
  rendu GDI de N++ ignore l'alpha, mais c'est conforme et robuste si un jour
  le rendu Direct2D est utilisé.
- **Numéros de ligne** : `SCI_STYLECLEARALL` (indispensable pour propager le
  fond noir) recopie `STYLE_DEFAULT` sur tous les styles, y compris
  `STYLE_LINENUMBER` (33). Depuis la v2.6, le plugin sauvegarde les couleurs
  de la marge avant le clear et les restaure après → la marge garde les
  couleurs du thème Notepad++ (lisibilité).
- **NPPM_GETFULLPATHFROMBUFFERID (NPPMSG+58)** et **NPPM_GETCURRENTBUFFERID
  (NPPMSG+60)** : valeurs vérifiées contre `Notepad_plus_msgs.h` (master).
  L'auto-détection par extension ne fonctionne que sur un fichier **enregistré**
  (un onglet non enregistré n'a pas de chemin, donc pas d'extension) — utilisez
  alors le menu du plugin. `_wcsicmp` rend la détection insensible à la casse.
- **`SCI_RESETELEMENTCOLOUR = 2755`** (vérifié dans `Scintilla.h` de
  notepad-plus-plus master ; 2754 = `SCI_GETELEMENTCOLOUR`) : utilisé depuis la
  v2.4 pour restituer au thème Notepad++ les couleurs d'éléments (caret,
  ligne courante) posées sur une vue Scintilla. Les couleurs d'éléments sont
  **par contrôle Scintilla, pas par buffer** : sans ce reset, le fond noir de
  la ligne courante persiste quand on quitte un buffer JCL/REXX pour un
  document non géré (bande noire suivant le curseur sur fond blanc).
- **Pas de logique de colonne 72** (`//*` de continuation en col. 72) dans
  cette v1 : les cartes de continuation sont colorées comme des opérandes,
  ce qui couvre l'usage courant.
- Notepad++ 8.4+ requis (Scintilla 5). Non testé avec Notepad++ 32 bits (voir
  l'option `-A Win32` de CMake si besoin).

## 4. Contenu du dépôt

```
udl/JCL-ISPF.xml                 UDL JCL v1, fond blanc (extensions jcl jcls proc)
udl/JCL-ISPF-v2.xml              UDL JCL v2, fond noir ISPF 3270
udl/REXX-ISPF.xml                UDL REXX v1, fond blanc (extensions rexx rex exec)
udl/REXX-ISPF-v2.xml             UDL REXX v2, fond noir ISPF 3270
autoCompletion/*.xml             auto-complétion REXX/JCL (UDL v1 et v2)

plugin/src/sci_min.h             constantes Scintilla 5 vérifiées (sous-ensemble)
plugin/src/npp_min.h             interface plugin Notepad++ (sous-ensemble vérifié)
plugin/src/JclRexxLexer.h/.cpp   machines à états JCL et REXX
plugin/src/JclRexxPlugin.cpp     point d'entrée DLL, menu, notifications
plugin/CMakeLists.txt            build MSVC / mingw-w64
plugin/build-mingw.sh            build en une commande avec w64devkit (sh build-mingw.sh)
samples/SAMPLE.jcl               jeu d'essai JCL (instream, continuations, IF/ELSE)
samples/SAMPLE.rexx              jeu d'essai REXX (commentaires imbriqués, ISPF, labels)
```
