# Privacy

Audionaut can report anonymous usage statistics to help improve the app.
This is **strictly opt-in**: nothing is ever sent unless you agree.

## Consent

On first launch Audionaut asks once. You can change your answer anytime with
the *Share anonymous usage statistics* toggle in **Settings → Privacy** —
the change takes effect immediately.

![Settings → Privacy: the opt-in toggle](img/settings-privacy.png)

## Update check

Separately from statistics, Audionaut checks once a day whether a newer
version exists — a single plain HTTPS request to its distribution channel
(the App Store for the Mac App Store build, GitHub for the builds
downloaded from GitHub Releases) that carries nothing about you
or your projects. If an update exists you're told once, with a button to
the store or download page; *Check for Updates…* (in the application menu on
macOS, in *Help* on Windows and Linux) asks on demand. The *Check for updates automatically* toggle in
**Settings → Privacy** turns the daily check off.

The button's link to the download page says that the visit comes from the
update dialog, and nothing else: the same fixed text for everyone, with
nothing about you or your installation in it.

## What is collected — and what is not

When enabled, Audionaut reports events such as app launches and which
features are used (for example, which menu command or CLI verb ran). Each
event carries only the event name and its context (an app version, a verb
name, an exit code).

The app launch event also says how the installation got here: the version
that ran before this one (so an update can be told from a first launch),
how many times the app has been started, and how many days ago it was
first started. Audionaut counts its launches in its preferences on your
machine for this; the numbers leave it only with the launch event, and so
only if you agreed.

Not collected, ever:

- audio or any project content
- file names or paths
- personal data or hardware identifiers

The install is identified by a random ID generated on your machine; it links
events from the same installation and nothing else. Events are sent to
Google Analytics; events that cannot be delivered (offline) are stored
locally and retried later.

## The command line follows the app

`audionaut-cli` obeys the same consent: it reports a single event per
invocation (the verb and its exit code) **only** if consent was granted in
the app, and never asks on its own. Setting the environment variable
`AUDIONAUT_DISABLE_ANALYTICS=1` silences the CLI regardless of consent —
useful in CI and scripts. Nothing can make the CLI report while consent is
denied or undecided.

## Other network access

Apart from usage statistics, Audionaut contacts the network in one other
case: when you first use *Separate Stems*, it downloads the separation
model (about 80 MB) from Hugging Face after asking you. The download
carries no information about you or your project, and the separation
itself runs entirely on your machine — see [Stem
separation](13-stem-separation.md).

## Where your choice is stored

The consent flag (`UsageStatsEnabled`) lives in Audionaut's ordinary
preferences store:

- **macOS** — the app container:
  `~/Library/Containers/com.voltmer-systems.audionaut/Data/Library/Preferences/`
- **Windows** — the registry under
  `HKEY_CURRENT_USER\Software\voltmer-systems\Audionaut`
- **Linux** — `~/.config/voltmer-systems/Audionaut.settings`

Deleting the key returns Audionaut to the undecided state, and it will ask
again on the next launch.
