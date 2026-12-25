# LED Bridge API

Every LED Bridge app can serve the same API, whether it reaches the strip itself or through a phone:

| Device            | How to turn it on                       | Reachable over                                          |
| ----------------- | --------------------------------------- | ------------------------------------------------------- |
| Android phone     | Always on while the app runs            | LAN, Bluetooth                                          |
| Windows, Linux PC | **API for other devices** in the client | LAN                                                     |
| Mac, iPhone, iPad | **Let other devices use the API**       | LAN; on iPhone and iPad only while the app is on screen |

It is HTTP/1.1 with JSON, identical over both connections:

| Connection | Address                                               | Encryption                           |
| ---------- | ----------------------------------------------------- | ------------------------------------ |
| LAN        | `https://DEVICE:43330`                                | TLS, self-signed certificate         |
| Bluetooth  | RFCOMM service `4c454442-7269-6467-6500-000000000001` | Bluetooth pairing; plain HTTP inside |

Every request except `/v1/hello` needs `Authorization: Bearer TOKEN`. Get a token from **Create an API token** or **Create API token** in the app, which also shows a ready-made `curl` command. A token works only on the device that made it.

```sh
curl -k --pinnedpubkey "sha256//KEY" -H "Authorization: Bearer TOKEN" \
     --json "{\"color\":\"#ff8800\",\"brightness\":60}" https://DEVICE:43330/v1/state
```

`-k` alone would accept any certificate; `--pinnedpubkey` is what makes sure it is your device. In Windows PowerShell 5.1 `curl` is something else and quoting differs, so use `cmd` there.

## GET /v1/state

```json
{
  "power": true, "color": "#ff8800", "effect": null, "brightness": 60, "speed": null,
  "strip": "LEDBLE-01-ABCD", "connected": true, "status": "ready"
}
```

The strip cannot report its state, so these are the values last sent since the app started, and `null` means unknown. `strip` is `null` until one is chosen. `connected` says whether changes reach the strip right now. `status` is `ready`, `no_strip`, `searching` or `wrong_password`; phones also report `connecting`, `bluetooth_off`, `location_off`, `no_permission` and `stopped`.

Computers, iPhones and iPads add `via`: `"strip"` when they are connected to the strip themselves, `"phone"` when they go through a phone, `null` when they are not connected.

## POST /v1/state

Send any of these. The answer is the new state.

| Field        | Value                                                  |
| ------------ | ------------------------------------------------------ |
| `power`      | `true` or `false`                                      |
| `color`      | `"#rrggbb"`; a few strips have no colors               |
| `effect`     | A number from `/v1/effects`; not together with `color` |
| `brightness` | `0`-`100`                                              |
| `speed`      | `0`-`100`, how fast the effect runs                    |

Choosing a color or effect also turns the light on, unless you send `"power": false`. Changes arriving faster than the strip can take them are merged and the newest wins, so sending one per slider movement is fine.

`200` means the change was handed to Bluetooth. The strip itself never confirms.

## GET /v1/effects

`{"effects": [{"id": 135, "name": "Three-color jump"}, ...]}`

The list depends on the kind of strip and is empty for kinds without effects, or while no strip is known.

## GET /v1/hello

Without parameters: `{"app": "LedBridge", "version": 1}`.

With `?client=ID&nonce=HEX` (32-64 lowercase hex digits), a paired client can check that it reached the right device before sending its token. The answer adds `name`, `certificate` (SHA-256 of the certificate, hex) and `proof`:

```
key   = SHA-256(token as text)
proof = HMAC-SHA-256(key, "LedBridge hello\n" + ID + "\n" + nonce + "\n" + certificate)
```

Accept the device only if `proof` matches **and** `certificate` is the one the TLS connection used.

## Errors

`{"error": "..."}` with one of these:

| Status        | Meaning                                                          |
| ------------- | ---------------------------------------------------------------- |
| 400           | Invalid JSON, field or value                                     |
| 401           | Unknown or missing token                                         |
| 404           | No such endpoint, or `/v1/hello` for a device that is not paired |
| 405           | Wrong method                                                     |
| 411, 413, 431 | Chunked, too large body (4 KB), too large headers (8 KB)         |
| 503           | No strip is chosen, or it is not connected                       |
| 504           | The strip did not take the change in time                        |

## Finding a phone

Only phones can be found this way; for other devices use the address that their app shows. Broadcast `{"app":"LedBridge","version":1,"role":"client"}` to UDP port 53329. The phone answers the sender with `{"app":"LedBridge","version":1,"role":"bridge","name":...,"port":43330,"certificate":...}`. This answer is not authenticated, so check `/v1/hello` before trusting it.

## Pairing by QR

The client shows this as a QR and the user scans it with the app. `id` and `token` are random:

```json
{"app": "LedBridge", "version": 1, "id": "32 hex digits", "name": "My laptop", "token": "64 hex digits"}
```
