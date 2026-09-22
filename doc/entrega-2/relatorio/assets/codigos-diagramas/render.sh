#!/bin/sh
# Gera os PNGs dos diagramas em assets/ e replica em slides/assets/ os da
# P1 e da P2, que são os que os slides usam.
# Requer plantuml (brew install plantuml). O limite de tamanho precisa ser
# levantado: o padrão do PlantUML é 4096 px e corta os diagramas maiores.
set -e
cd "$(dirname "$0")"
plantuml -DPLANTUML_LIMIT_SIZE=16384 -tpng -o .. ./*.puml
cp ../p1-*.png ../p2-*.png ../../../slides/assets/
echo "PNGs em assets/ e em slides/assets/"
