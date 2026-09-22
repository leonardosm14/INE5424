#!/bin/sh
# Gera os PNGs dos diagramas em assets/ e replica em Slides/assets/.
# Requer plantuml (brew install plantuml). O limite de tamanho precisa ser
# levantado: o padrão do PlantUML é 4096 px e corta os diagramas maiores.
set -e
cd "$(dirname "$0")"
plantuml -DPLANTUML_LIMIT_SIZE=16384 -tpng -o .. ./*.puml
cp ../*.png ../../../Slides/assets/
echo "PNGs em assets/ e em Slides/assets/"
