# Security Policy

## Security Architecture

SysPulse is designed with least-privilege execution and local-first privacy:

1. **No Shell Interpolation on Privileged Actions**
   - Package and service names are strictly validated against `[A-Za-z0-9._@+-:]` (`is_valid_identifier`) and cannot begin with `-`.
   - Privileged actions (`apt-get`, `snap`, `systemctl`) use `execvp` via `pkexec` (GUI) or `sudo` (CLI), avoiding shell command injection.

2. **Local Authentication & File Permissions**
   - Passwords are never stored in plaintext. SysPulse uses OpenSSL `PKCS5_PBKDF2_HMAC` (SHA-256, 100,000 iterations, 16-byte random salt) and constant-time digest verification (`CRYPTO_memcmp`).
   - Session tokens are generated via OpenSSL `RAND_bytes`.
   - User data directories (`$XDG_DATA_HOME/syspulse`, `$XDG_CONFIG_HOME/syspulse`) are restricted to `0700`, and `syspulse.db` is restricted to `0600`.

3. **Local-Only WebKitGTK Sandbox**
   - The Bootstrap 5 UI assets are bundled locally offline (`assets/ui/`) with zero external CDN requests at runtime.
   - `WebKitWebView` enforces a strict `file://` navigation policy, blocking remote network navigations inside the dashboard.
   - All dynamic strings rendered from system state are escaped (`json_escape` in C++ and HTML entity escaping in JS).

## Reporting a Vulnerability

Please open a private security advisory in the repository or contact the maintainers before public disclosure.
