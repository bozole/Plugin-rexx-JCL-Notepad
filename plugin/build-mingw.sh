#!/bin/sh
set -e
cd "$(dirname "$0")"
g++ -std=c++17 -O2 -Wall -Wextra -shared -static -static-libgcc -static-libstdc++ \
    -o JclRexxIspf.dll src/JclRexxPlugin.cpp src/JclRexxLexer.cpp src/JclRexxTransfert.cpp
echo ""
echo "Compilation reussie : $(pwd)/JclRexxIspf.dll"
