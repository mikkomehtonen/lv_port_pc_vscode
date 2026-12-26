docker run --rm -it \
  -v "$PWD:/config" \
  ghcr.io/esphome/esphome:2026.12.2 \
  config firmware/radar-360.yaml
