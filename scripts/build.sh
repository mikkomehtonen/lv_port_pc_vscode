docker run --rm -it \
    -v "$PWD:/config" \
    ghcr.io/esphome/esphome:2026.12.2 \
    compile firmware/radar-360.yaml
