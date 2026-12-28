# KeyMint and Gatekeeper on Samsung's trusted application

One HAL service for keys and passwords that stay in the secure world. It talks
to `skeymast`, the application that stock's HALs use, over the kernel's QSEECOM
TEE driver, in the messages that
[the protocol notes](../bringup-notes/trusted-app-protocols.md) describe. None
of stock's libraries is used. It serves:

* `IKeyMintDevice` (version 4): keys are made, kept and used in the secure
  world. Android only holds them encrypted.
* `IGatekeeper`: checks the screen lock, and slows down who guesses at it.
* `ISharedSecret` and `ISecureClock`: both are the application's own.

**Not tried on the tablet yet**, so it isn't the default. Build with
`GTS6LWIFI_SECURE_KEYS=true` to have it in place of the software HALs.
**Changing that needs /data erased**: neither can read the other's keys, and
/data itself is encrypted with one of them.

## What the application can't do

It is a keymaster 4.0 one, and KeyMint has grown since. This is how the
difference shows:

| What | Here |
| --- | --- |
| Key agreement (`AGREE_KEY`), attest keys (`ATTEST_KEY`), keys attested with those, Curve 25519, RSA-OAEP with another mask digest than SHA-1 | Made by AOSP's software KeyMint in this service. The keys say so: their security level is software |
| `MAX_BOOT_LEVEL`, `USAGE_COUNT_LIMIT` | Android's keystore enforces them |
| `EARLY_BOOT_ONLY` | Refused. keystore2 has another way, which `device.mk` sets |
| ML-DSA and ML-KEM (KeyMint 5) | Not there. The software HAL has ML-DSA |
| Remote key provisioning | Not there: attestations use the keys the factory gave this tablet |

A key's certificate has no valid signature if the key can't sign it: it isn't
for signing, wants the user's presence, or has no SHA-2 digest of 256 bits or
more.

Attestation reads the factory's keys (`/mnt/vendor/efs/DAK`), which are mounted
read-only and never written. They only fit this one tablet, and the application
gets them as they are stored, encrypted.

## Files

| File | What it has |
| --- | --- |
| `Messages` | The messages, in DER |
| `Skeymast` | The connection to the application, over [`trusted_app/`](../trusted_app) |
| `Conversions` | Between KeyMint's types and the application's |
| `Certificates` | The factory's certificates, and those of keys without attestation |
| `KeyMintDevice`, `KeyMintOperation`, `SharedSecret`, `Gatekeeper` | The interfaces |

## Testing

First, on a build without it, check that the application loads at all
([how](../qsee-supplicant/README.md#testing)), with `skeymast` as its name:

```bash
adb shell qsee-app-loader qcom/sm8150/samsung/gts6lwifi/skeymast
```

Then build with `GTS6LWIFI_SECURE_KEYS=true`, install, erase /data, and set a
screen lock. What to look at if it doesn't start:

```bash
adb shell "dmesg | grep -e qsee -e keymint"
```

AOSP's tests: `VtsAidlKeyMintTargetTest`, `VtsHalGatekeeperTargetTest`,
`VtsAidlSharedSecretTargetTest` and `VtsAidlSecureClockTargetTest`. The first
will fail where the table above says so.

`gts6lwifi_keymint_test` has the unit tests, against a stand-in for the
application.
