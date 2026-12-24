docker run --rm -it \
    --net=host \
    -v "$PWD:/config" \
    ghcr.io/esphome/esphome:2026.12.2 \
    upload firmware/radar-360.yaml --device radar21en.local
