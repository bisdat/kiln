# Kiln Enshrouded Dedicated Server (Docker)

Docker image, Compose setup, lifecycle manager, and tests for hosting a Kiln-modded Enshrouded dedicated server.

- Full guide and configuration reference: [`docs/kiln/docker-server.md`](../../docs/kiln/docker-server.md)
- Quick start: copy `compose.yml` and `.env.example` (to `.env`), then run `docker compose up -d`
- Build & push helpers: `./build.sh` and `./push.sh`
- Run unit tests: `python3 -m unittest discover -s docker/server/tests -v`
