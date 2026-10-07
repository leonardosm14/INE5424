#!/bin/sh
# Gera os PNGs dos diagramas em assets/ e replica em slides/assets/.
set -e
cd "$(dirname "$0")"
plantuml -DPLANTUML_LIMIT_SIZE=16384 -tpng -o .. ./*.puml
cp ../*.png ../../../slides/assets/
echo "PNGs em assets/ e em slides/assets/"
