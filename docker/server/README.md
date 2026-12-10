# Kiln Enshrouded Dedicated Server (Docker)

Docker image, Compose setup, lifecycle manager, and tests for hosting a Kiln-modded Enshrouded dedicated server.

- Full guide and configuration reference (single UDP `QUERY_PORT`, Kilnwarden reverse proxy settings, and external-orchestrator supervision): [`docs/kiln/docker-server.md`](../../docs/kiln/docker-server.md)
- Quick start: copy `compose.yml` and `.env.example` (to `.env`), then run `docker compose up -d`
- Build & push helpers: `./build.sh` and `./push.sh` (`push.sh` uses `scripts/oci_push.py` for `registry.frostdev.io` with 16 MiB chunked blob uploads and auto-loads `~/.config/kiln-release/registry.env`, while `--ghcr` pushes mirrors via `docker push`)
- Run unit tests: `python3 -m unittest discover -s docker/server/tests -v`
