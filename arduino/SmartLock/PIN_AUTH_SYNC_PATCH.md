# PIN authentication and synchronization change

## PIN flow

- `AUTHENTICATING` counts down only while the PIN is being entered.
- Pressing `#` calls `submitPin()`, sets `pinChecking`, clears the countdown, and changes the OLED text to `VERIFYING PIN`.
- PIN verification has its own 60-second worker timeout. A slow hash check therefore cannot be cancelled by the normal authentication countdown.
- The result then returns either `AUTHORIZED` or `INVALID_PIN`; both paths clear the PIN input and return to the normal state.

## Synchronization flow

While a new dashboard configuration is being saved and applied, keypad, RFID, fingerprint, and remote commands are blocked together. The OLED now shows:

```text
SYNC AUTH
Waiting for sync
```

After `CONFIG_APPLIED` is received, authentication is enabled again for all methods. This avoids using a credential before the device has received the latest dashboard state.
