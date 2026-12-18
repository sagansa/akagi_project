# FireLink production preparation (Ubuntu/Debian + Cloudflare Tunnel)

These are deployment templates only. No SSH connection, Cloudflare Tunnel, DNS record, Access policy, systemd service, or firmware upload has been created from this repository yet.

The current application is a prototype monitor, not a fire-dispatch service or a replacement for the smoke alarm. Keep the alarm intact and operational; use only its built-in TEST button.

## Intended topology

```text
Browser -- HTTPS + Cloudflare Access email login --> firelink.sagansa.id
ESP32   -- HTTPS + Cloudflare Access service token --> ingest.firelink.sagansa.id
                                                       |
Cloudflare Tunnel (outbound only) ---------------------+
                                                       v
                                            127.0.0.1:8000
                                            Python + SQLite
```

- The dashboard hostname is protected by an interactive Cloudflare Access allowlist.
- The ingest hostname is protected by a Cloudflare Access **Service Auth** policy. The server accepts only `POST /api/events` and `POST /api/heartbeat` on that hostname; GETs and static files are rejected there.
- Both tunnel routes reach the same app on loopback. `firelink.service.example` binds to `127.0.0.1:8000`; do not expose port 8000 through the router or firewall.
- `FIRELINK_SERVER_BASE_URL` on the ESP32 must be `https://ingest.firelink.sagansa.id`. HTTPS certificate verification uses the ESP32 Arduino core's built-in CA bundle and waits for NTP time before sending requests.
- The ESP32 service-token secret is embedded in firmware and can be extracted from a physically accessible board. Restrict that token to this ingest Access application and rotate/re-upload it if the board is lost or compromised.

## Files

- `cloudflared/config.example.yml`: replace the tunnel UUID and credentials path on the server. Keep the final catch-all 404 rule.
- `systemd/firelink.service.example`: copy to `/etc/systemd/system/firelink.service` after placing the project at `/opt/firelink` and creating the unprivileged `firelink` account.
- `../firmware/FireLinkLocal/secrets.example.h`: copy locally to `secrets.h`, then set Wi-Fi and Cloudflare Access service-token values. The actual `secrets.h` is excluded from Git; never commit or send it in chat.

## Deployment steps (run later, after SSH access is provided)

1. **Prepare the host.** Confirm the Ubuntu/Debian release and that the server is always on. Install Python 3.9+ and `cloudflared` from Cloudflare's official package instructions. Create an unprivileged `firelink` user and deploy this project under `/opt/firelink`; make its directories readable/traversable and files readable by that user (typically directories `0755`, files `0644`), but not writable by the service account.
2. **Install the app service.** Copy `systemd/firelink.service.example` to `/etc/systemd/system/firelink.service`, review the fixed `/opt/firelink` paths, then run `systemctl daemon-reload`, `systemctl enable --now firelink`, and verify `systemctl status firelink`. The database is stored in `/var/lib/firelink/events.sqlite3`, outside the release tree.
3. **Create a named Tunnel.** Create a Cloudflare Tunnel and keep its credentials JSON under `/etc/cloudflared/` with root-only permissions. Copy `cloudflared/config.example.yml` to `/etc/cloudflared/config.yml`; replace the tunnel UUID and credentials filename without committing the real file.
4. **Route both hostnames.** Create Tunnel DNS routes for `firelink.sagansa.id` and `ingest.firelink.sagansa.id`. The Cloudflare zone already uses Cloudflare nameservers, but those host records were absent at the time these templates were prepared. Keep the catch-all 404 ingress rule and do not configure router port forwarding.
5. **Configure Cloudflare Access.** Create two self-hosted applications:
   - `firelink.sagansa.id`: allow only the selected human email identities to use the interactive login.
   - `ingest.firelink.sagansa.id`: add a Service Auth policy for the ESP32 service token; do not add an unauthenticated Allow/Bypass policy.
6. **Configure the ESP32 locally.** Copy `secrets.example.h` to the ignored `secrets.h`; enter Wi-Fi values, the ingest HTTPS base URL, the Access client ID, and the Access client secret. Do not upload until the firmware's existing full-flash-backup and explicit-approval requirements are satisfied. Never use `setInsecure()` to bypass TLS validation.
7. **Verify access boundaries.** After DNS and Access are configured, confirm that the dashboard hostname requires the allowed login, the ingest hostname rejects browser GET/static requests, and a service-token-authenticated ESP32 can POST heartbeat/event data. Confirm unauthenticated POSTs are denied by Access.

## Backups and rollback

Before exposing the service, test a database backup using SQLite's online backup API rather than copying a live database file:

```sh
sudo install -d -o firelink -g firelink -m 0700 /var/backups/firelink
stamp="$(date -u +%Y%m%dT%H%M%SZ)"
sudo -u firelink python3 -c 'import sqlite3,sys; s=sqlite3.connect(sys.argv[1]); d=sqlite3.connect(sys.argv[2]); s.backup(d); d.close(); s.close()' \
  /var/lib/firelink/events.sqlite3 "/var/backups/firelink/events-${stamp}.sqlite3"
```

For rollback, stop `firelink`, restore the last verified application release and SQLite backup, verify file ownership (`firelink:firelink` for the database), then start `firelink` and re-check the dashboard and API. Keep a copy of the prior release until the new version passes the post-deploy checks.

## Not covered by these files

- No actual Cloudflare tunnel UUID, credential JSON, Access token, Wi-Fi password, DNS record, or login identity is included.
- No server SSH access or production deployment has been performed.
- Cloudflare Access/Tunnel configuration and TLS from the ESP32 can only be end-to-end verified after the host, DNS routes, and Access policies are configured.
