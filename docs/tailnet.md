# Tailnet: CAPIO servers over a private virtual network

The `tailnet` backend lets CAPIO servers that cannot reach each other directly (different sites, NAT, firewalls)
exchange data over a private virtual network that only CAPIO sees:

```
   site A (NAT)                        public IP                       site B (NAT)
 ┌──────────────┐                 ┌───────────────┐                 ┌──────────────┐
 │ capio_server │──── control ───▶│   Headscale   │◀─── control ────│ capio_server │
 │  (userspace  │   (enrolment,   │  + DERP relay │   (enrolment,   │  (userspace  │
 │  WireGuard)  │    node list)   └───────────────┘    node list)   │  WireGuard)  │
 └──────┬───────┘                                                    └───────┬──────┘
        └───────────── direct WireGuard tunnel, or via the DERP relay ───────┘
```

- **Headscale** is the control server, hosted by you. Servers enroll with it and it tells each one how to reach the
  others. It never sees the data.
- Each `capio_server` is a **userspace WireGuard node** (libtailscale): no root, no TUN device, no system-wide
  Tailscale, invisible to the rest of the machine.
- **Discovery** asks the tailnet node inside the server which other machines it sees, so servers find each other as they
  come and go. It needs no key.
- NAT traversal comes for free. If a direct tunnel is impossible, the traffic goes through the DERP relay embedded in
  Headscale (still encrypted end to end).

Throughput is that of a userspace network stack (a few Gbit/s at best). It suits edge links; keep the `mtcl` backend
for a fast local fabric.

This guide has three parts: [deploy Headscale](#1-deploy-headscale), [build CAPIO with the feature](#2-build-capio), and
[run the servers](#3-run-the-servers).

## 1. Deploy Headscale

Tested with Headscale **v0.29.8**. Pin the version you tested; the configuration changes between releases.

### Requirements

- A machine with a **public IP address** that you control, with Docker and Docker Compose.
- A DNS name for it, e.g. `hs.example.org` (an `A` record to the public IP), or a free name from
  [sslip.io](#no-domain-use-sslipio).
- These ports open towards the internet (firewall and cloud security group):

  | Port     | Use                                                                 |
  |----------|---------------------------------------------------------------------|
  | 443/tcp  | Headscale (control protocol, REST API) and the embedded DERP relay  |
  | 80/tcp   | Let's Encrypt certificate challenge (HTTP-01) and renewal           |
  | 3478/udp | STUN, which helps nodes find a direct path through their NATs       |

### No domain? Use sslip.io

[sslip.io](https://sslip.io) is a wildcard DNS service: the name `203-0-113-10.sslip.io` resolves to `203.0.113.10`, so
you get a DNS name without owning a domain. Write your public IP with dashes and use that name wherever this guide says
`hs.example.org`: in `server_url`, in `tls_letsencrypt_hostname`, and in the `control_url` of the
CAPIO servers.

- sslip.io only provides the name. You still need a TLS certificate, and Headscale's built-in Let's Encrypt gets one for
  that name as usual (public port 80 must reach Headscale). A self-signed certificate does not work: libtailscale
  validates the certificate and cannot skip the check.
- All `*.sslip.io` names share Let's Encrypt's rate limits with every other sslip.io user. If the certificate request
  fails with a rate-limit error, wait and retry, or use your own domain. This was not tested here.
- Do not fall back to plain HTTP outside a quick local test: the keys would travel unencrypted, and the embedded DERP
  relay (the fallback for nodes behind strict NATs) needs HTTPS.
- The name is tied to the IP: if the IP changes, the name, `server_url` and every server's configuration change with it.

### The quick way: a script

`scripts/setup_headscale.sh` does this whole section for you, by asking questions: Caddy for HTTPS, Headscale, and
optionally Authelia (log in with a user name and a password) and Headplane (web UI). Run it on the machine with the
public IP. It needs Docker with the compose plugin, bash, openssl and awk.

```bash
# From a clone of the repository
scripts/setup_headscale.sh             # asks, writes the files in ~/capio-headscale, and starts the containers
scripts/setup_headscale.sh --no-start  # only writes the files

# Without a clone: the script downloads the files it needs, from the same ref, to a temporary folder
curl -fsSL https://raw.githubusercontent.com/High-Performance-IO/capio/<ref>/scripts/setup_headscale.sh \
  | CAPIO_HS_REF=<ref> sh
```

`<ref>` is a branch, a tag or a commit: use a tag or a commit to run exactly what you read. The script reads your
answers from the terminal, so it works in a pipe.

It asks for the public IP and DNS name (sslip.io if you have no domain), the names of the CAPIO workflows (each gets the
tag `tag:<name>` in `tagOwners`), the access policy, and, with Authelia, the administrator's user name and password. At
the end it prints the CAPIO configuration and the commands to create a tagged pre-auth key or to tag a node.

- Every question has an environment variable (`CAPIO_HS_*`, see `--help`), and `--yes` takes the defaults, to run it
  without asking (the password then needs `CAPIO_HS_ADMIN_PASSWORD`).
- Nothing about the files is in the script: `scripts/headscale/templates/` has a template for each file (with
  `{{NAME}}`, `{{#if NAME}}`, `{{#unless NAME}}` and `{{#each NAME}}`, see `scripts/headscale/render.awk`),
  `scripts/headscale/manifest.txt` says where each one goes, and `scripts/headscale/defaults.env` has the default
  values, such as the versions of the images (they can also be set in the environment, e.g. `HEADSCALE_IMAGE`).
- If the directory already has a setup, the old files are moved to `backup-<date>/` first.

If you use it, you can skip the rest of this section, which does the same by hand.

### Files

```bash
mkdir -p ~/headscale/{config,lib} && cd ~/headscale
curl -fsSL https://raw.githubusercontent.com/juanfont/headscale/v0.29.8/config-example.yaml \
  -o config/config.yaml
```

Edit `config/config.yaml`. These are the keys to change (all exist in the example; leave the others as they are):

```yaml
server_url: https://hs.example.org         # what the nodes use; must be https for the DERP relay
listen_addr: 0.0.0.0:443

# Certificate from Let's Encrypt, obtained and renewed by Headscale itself
acme_email: you@example.org
tls_letsencrypt_hostname: hs.example.org
tls_letsencrypt_listen: ":80"
tls_letsencrypt_challenge_type: HTTP-01

derp:
  server:
    enabled: true                          # relay for the nodes that cannot connect directly
    ipv4: 203.0.113.10                     # the public IP of this machine
    ipv6: "2001:db8::10"                   # remove this line if the machine has no public IPv6
    stun_listen_addr: "0.0.0.0:3478"
  urls: []                                 # do not use the public DERP relays of Tailscale Inc.

dns:
  magic_dns: true
  base_domain: capio.internal              # any name, but not under the domain of server_url

policy:
  mode: file
  path: /etc/headscale/policy.hujson

node:
  ephemeral:
    inactivity_timeout: 5m                 # an ephemeral node that is gone leaves the list after 5 minutes
```

Keep `metrics_listen_addr` and `grpc_listen_addr` on `127.0.0.1`. Check the file:

```bash
docker run --rm -v "$PWD/config:/etc/headscale:ro" -v "$PWD/lib:/var/lib/headscale" \
  docker.io/headscale/headscale:v0.29.8 configtest
```

### Access policy: only CAPIO nodes talk to each other

Without a policy every node can reach every other one, and the CAPIO nodes need no tag. This policy closes the network:
only the nodes tagged `tag:capio` reach each other, so **with it every CAPIO node must have the tag**. Create
`config/policy.hujson`:

```jsonc
{
  // Who may put the tag on a node: the user "capio" (note the trailing @)
  "tagOwners": {
    "tag:capio": ["capio@"]
  },
  // CAPIO nodes can talk to each other on the CAPIO port, and nothing else
  "acls": [
    {
      "action": "accept",
      "src": ["tag:capio"],
      "dst": ["tag:capio:7601"]
    }
  ]
}
```

7601 is `capio.backend.config.tailnet.port`; change both if you change it. A personal device on the same Headscale is
not able to reach (or even see) the CAPIO nodes.

### Run it

`docker-compose.yml`:

```yaml
services:
  headscale:
    image: docker.io/headscale/headscale:v0.29.8
    container_name: headscale
    restart: unless-stopped
    read_only: true
    tmpfs:
      - /var/run/headscale
    ports:
      - "80:80"
      - "443:443"
      - "3478:3478/udp"
    volumes:
      - ./config:/etc/headscale:ro
      - ./lib:/var/lib/headscale          # database, keys and certificates: back it up
    command: serve
    healthcheck:
      test: ["CMD", "headscale", "health"]
```

```bash
docker compose up -d
docker compose logs -f headscale          # wait for "listening and serving HTTP on: 0.0.0.0:443"
curl https://hs.example.org/health        # {"status":"pass"}
```

The first start asks Let's Encrypt for a certificate: it fails if port 80 is not reachable from the internet or the DNS
name does not point to this machine yet. The container has no shell: run the commands below with `docker exec`.

> Already have a reverse proxy (Caddy, nginx) on that machine? (This variant was not tested.) Leave the `tls_*` keys empty, let Headscale listen on
> `127.0.0.1:8080`, and proxy `https://hs.example.org` to it **with WebSocket/HTTP upgrade enabled**. The embedded DERP
> relay and STUN still need 443 and 3478/udp to reach Headscale.

### Create the user and the keys

```bash
alias hs='docker exec headscale headscale'

hs users create capio
hs users list                              # note the ID of "capio" (1 on a new installation)

# Pre-auth key that the CAPIO servers use to join the network.
# Reusable (all servers use it), ephemeral (a node leaves the list when its server stops) and tagged.
hs preauthkeys create --user 1 --reusable --ephemeral --tags tag:capio --expiration 24h
```

The pre-auth key is the only key that CAPIO needs. It is a secret: you put it in the CAPIO configuration file of each
node (see section 3), so protect that file. It is needed only when a server starts, so a short expiration is fine;
create a new one before the next run. To revoke it early: `hs preauthkeys expire --id <ID>`.

Reload the policy after editing it, without a restart: `docker kill -s HUP headscale`.

### Tags: optional, and recommended

Servers find each other **without tags**: each one connects to every machine that is online in the tailnet, the two tell
each other the name of their workflow (`CAPIO_WORKFLOW_NAME`), and they stay connected only if it is the same. Machines
that run no CAPIO server are ignored.

A tag is worth having when the tailnet is not only for CAPIO:

- The [access policy](#access-policy-only-capio-nodes-talk-to-each-other) can then let only the CAPIO nodes reach each
  other. With that policy the tag is required.
- With `capio.discovery.config.headscale.tag` set, a server contacts only the machines that have that tag. This is a
  filter to save connections, not a protection: only the policy decides who can connect.

There are two ways to give the tag:

- **A tagged pre-auth key** (`--tags`, as above): every node that joins with it has the tag, with nothing to do by hand.
  This is the simplest way.
- By hand, after the node joined (for a node that logged in with the URL, which has no key):
  `hs nodes tag -i <node ID> -t tag:capio`. The tag stays, because a node without a key is not ephemeral.

If your Headscale user is not `capio`, use its name in `tagOwners` (e.g. `"alice@"`) and its ID in the commands above.

### With a web UI

With [Headplane](https://github.com/tale/headplane) the same can be done in the browser (labels may differ between
versions; if the form has no tag field, use the command above):

1. **Settings → Auth Keys → Create auth key**: choose the user, turn on **Reusable** and **Ephemeral**, and set the ACL
   tag `tag:capio`. Put this key in `auth_key` (section 3).
2. **Access Control**, if you have a policy: check that it has the `tagOwners` and `acls` entries above.
3. **Machines**, once the servers run: each one shows `tag:capio`. To tag a running one by hand, use its **⋯** menu,
   **Edit ACL tags**. This lasts only as long as the node, so create a tagged key for the next runs.

### Changing the key of a server that already joined

A server keeps its identity in `state_dir` (default `.capio_tailnet`, in the directory it was started from), and may
reuse it instead of registering with the new key. To replace an untagged key with a tagged one, stop the server, delete
its identity there (the subdirectory with the name of the server) and start it again.

## 2. Build CAPIO

The feature is **off by default**: without the flag nothing of it is compiled and no dependency is looked for. The
configuration keys below are still accepted, and ignored; asking for the `tailnet` backend or the `headscale` discovery
gives a warning, and the server falls back to `none` and to `fs`.

```bash
cmake -S . -B build -DCAPIO_ENABLE_TAILNET=ON
cmake --build build
```

| CMake option                     | Default | Meaning                                                                                       |
|----------------------------------|---------|-----------------------------------------------------------------------------------------------|
| `CAPIO_ENABLE_TAILNET`           | `OFF`   | The `tailnet` backend and the `headscale` discovery.                                          |
| `CAPIO_TAILNET_LIBTAILSCALE`     | `ON`    | With the flag above: the real network transport. `OFF` builds only the code and the tests.    |

libtailscale (`tailscale.h` and `libtailscale`) is used if installed. Otherwise a pinned commit is downloaded and built, which needs
the **Go** toolchain (upstream asks for a very recent version, 1.27 at the time of writing) and takes a few minutes.

## 3. Run the servers

On every node (the nodes need only outbound access to `hs.example.org`), with this configuration file:

```yaml
capiocl:
  workflow_name: CAPIO                    # the same on every server that must work together
capio:
  backend:
    selected: tailnet
    config:
      - tailnet:
          control_url: https://hs.example.org
          auth_key: "hskey-auth-..."      # the pre-auth key; without it, the server prints a URL to log in
  discovery:
    selected: headscale                   # needed: the default discovery, mcast, does not see the tailnet
```

```bash
capio_server capio.yaml
```

The key is a secret, and `capio_server --print-config` shows it. It can also come from the environment
(`CAPIO_TAILNET_AUTHKEY`); when both are set, the file wins.

To contact only the machines with a tag, name it. It is never derived from the name of the workflow:

```yaml
  discovery:
    selected: headscale
    config:
      - headscale:
          tag: "tag:capio"
```

### What the discovery does

libtailscale gives a server its place in the network and its connections, but knows nothing of CAPIO: it does not say
when to connect, nor to whom. The `headscale` discovery does. Every few seconds it reads the list of machines from the
tailnet node of the server, and asks the backend to connect to those that are online. That is how a server that starts
later, or comes back, joins the others. It works only with the `tailnet` backend.

The names:

The names:

- A server joins the tailnet with the **host name of its machine**, like the node name of the other backends (its first
  label, lower case, as a valid DNS name: `Node_1.cluster.org` becomes `node-1`). Set
  `capio.backend.config.tailnet.hostname` to choose another one. Names must be **unique**: Headscale renames a duplicate
  (`node1-1`), and the servers would no longer find each other by name.
- The discovery does not look at the names of the machines: the servers of a workflow are found whatever they are.
- All servers listen on the same port (`capio.backend.config.tailnet.port`, default 7601).
- `capio.backend.config.tailnet.auth_key` is optional. Without it (and without `CAPIO_TAILNET_AUTHKEY`) the server prints
  a URL and waits until you open it and add the node in Headscale: with OIDC configured in Headscale the URL asks you to
  log in, and without it the page shows the `headscale nodes register` command to run. Such a node is not ephemeral: it
  stays in Headscale (`hs nodes delete` removes it) when the server stops, and the next starts join without asking again.
- `capio.backend.config.tailnet.state_dir` (default `.capio_tailnet`) holds the node identity, so that the node enrolls
  only once. It is relative to the directory where the server starts: use an absolute path to start it from anywhere. Use a different directory
  for each server if several run in one place.

### What you should see

```
Starting CAPIO with tailnet backend
Tailnet backend listening as n1 on port 7601
Server instance successfully started!
Discovered node n2 (tailnet:n2:7601)                          <- yellow
Successfully connected to server n2 (outgoing)                   <- green
```

`Discovered node` names every machine of the tailnet: one with no server is followed by `No CAPIO server answers on ...`,
and one of another workflow by `Ignoring server ...`. The other server prints `Discovered node n1 ...` and `Successfully connected to server n1 (incoming)`. The
server with the smaller name dials; the other waits. The lines of the embedded Go client (`tsnet running ...`) are also
printed on startup.

On the Headscale machine, `hs nodes list` shows the servers by their host name, with the tag of their key, ephemeral and
connected. They disappear a few minutes after their server stops.

### Troubleshooting

| Symptom                                                         | Cause and fix                                                                                                     |
|-----------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------|
| `Tailnet backend failed: cannot join the tailnet`               | Wrong `control_url`, expired or mistyped `auth_key`, or no outbound access to Headscale.             |
| `Headscale discovery failed: ...`                               | The tailnet node of the server does not answer. The message is printed once, and the discovery goes on trying. |
| Servers are online in Headscale but never get `Discovered node ...` | The policy hides one from the other: with a policy for tagged nodes, every node needs the [tag](#tags-optional-and-recommended). Or `capio.discovery.config.headscale.tag` is set, and the other node does not have it. |
| `Ignoring server ...: it is of the workflow ...`               | The servers have different workflow names (`CAPIO_WORKFLOW_NAME`, or `capiocl.workflow_name`). With an empty name, the other server is of an older build. |
| `Discovered node ...`, then `No CAPIO server answers on ...`   | That machine runs no CAPIO server, or the policy blocks the port (it must be `capio.backend.config.tailnet.port`). |
| Works in the lab, not across sites                              | UDP 3478 or 443 closed on the Headscale machine, so there is no STUN and no relay. Check the firewall.            |
| `Backend tailnet does not exist`                                | CAPIO was built without `-DCAPIO_ENABLE_TAILNET=ON`.                                                              |
| `libtailscale support is not compiled in`                       | Built with `-DCAPIO_TAILNET_LIBTAILSCALE=OFF`.                                                                    |

## Try it locally first (Docker only)

To rehearse everything on one machine without a public IP, run Headscale over plain HTTP and two servers on a Docker
network. Use the configuration of section 1 with `server_url: http://hs:8080`, `listen_addr: 0.0.0.0:8080`, no `tls_*`
keys and no embedded DERP:

```bash
docker network create hsnet
docker run -d --name hs --network hsnet -v "$PWD/config:/etc/headscale:ro" -v "$PWD/lib:/var/lib/headscale" \
  --tmpfs /var/run/headscale docker.io/headscale/headscale:v0.29.8 serve
# create the user and the pre-auth key as above (docker exec hs headscale ...), then start two containers with
# `--network hsnet --hostname n1` and `--hostname n2` that run capio_server with the commands of section 3.
```

## Security notes

- Use **ephemeral, tagged, short-lived** pre-auth keys and the ACL above, so that only CAPIO nodes reach each other.
- The REST API of Headscale is served on the same public port as the nodes, and an API key gives full administration of
  it: the servers do not need one.
- `auth_key` is in the configuration file or the environment: keep the file readable only by
  the user running the server.
- The state directory (`state_dir`) contains the private key of the node: keep it private to the user running the server.
