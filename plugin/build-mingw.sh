#!/bin/sh
set -e
cd "$(dirname "$0")"
g++ -std=c++17 -O2 -Wall -Wextra -shared -static -static-libgcc -static-libstdc++ \
    -o JclRexxIspf.dll src/JclRexxPlugin.cpp src/JclRexxLexer.cpp src/JclRexxTransfert.cpp \
    -lgdi32 -luser32 -ladvapi32 -lshell32
# -lgdi32    : CreateFontW / DeleteObject (police de la fenetre de transfert)
# -luser32   : fenetres, messages (implicite mais explicite = sur)
# -ladvapi32 : registry / profils (GetPrivateProfileString...)
# -lshell32  : réservé pour usage futur
echo ""
echo "Compilation reussie : $(pwd)/JclRexxIspf.dll"
