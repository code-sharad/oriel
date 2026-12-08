# Security policy

## Reporting

Please report vulnerabilities privately through GitHub's **Security →
Report a vulnerability** form on this repository. Do not open a public issue
for a security problem.

Useful details: the Oriel version (`oriel --version`), the Qt/WebEngine
version, your session type (Wayland or X11), reproduction steps, and any logs
from `QT_FORCE_STDERR_LOGGING=1 oriel`.

## Supported versions

Security fixes go to the latest 0.1.x release. Older versions are not
maintained.

## Scope

Oriel runs WhatsApp Web in a dedicated Chromium profile and bridges
notifications and links. Reports about the app itself, its D-Bus notification
handling, link routing, the `oriel --setup` changes, or the profile migration
are in scope. Vulnerabilities in WhatsApp Web or Qt WebEngine should also be
reported to their upstream projects.

Oriel stores the WhatsApp session locally under `~/.local/share/oriel` and
does not send data anywhere except to WhatsApp. A report that shows it doing
otherwise is in scope.
