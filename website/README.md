# Clarus website (version 6)

A plain static site, no build step:

- `index.html`: the landing page, in the same black and orange as the Clarus app, with
  screenshots of Clarus 1.1.0 (Voice effects, Mixer, Phone mic, Live AI, light look) and
  of Clarus Mic on Android.
- `privacy.html` and `terms.html`: Clarus Mic's privacy policy and terms. The text is
  unchanged; only the look is new.
- `credit.html`: every project Clarus and this site use, with its licence. The app's
  Settings > About opens it at `https://clarusmic.com/credit`, so keep the file name.
  `credit/index.html` only redirects there, for older copies of the app.
- `css/components.css` and `js/components.js`: seven components from 21st.dev (Background
  Paths, Dot Pattern, Border Beam, Marquee, Magic Card, AI Voice Input,
  Accordion), rebuilt in plain CSS and JavaScript. `CREDITS.md` lists each one's author,
  page and MIT licence.
- `js/i18n.js`, `js/language-pick.js`, `css/languages.css` and `i18n/`: the 20 languages and the
  language menu. The site starts in the browser's language; `?lang=fr` opens it in one. The pages
  are written in English and `i18n/<language>.js` holds the translations, keyed by the English
  text: when you change a text on a page, change its key in each file too, then run
  `node tools/i18n-check.mjs`. On the policy and terms pages a line says that the English applies.
- `img/`: screenshots (WebP), the icon and favicon. `fonts/`: Barlow and Barlow Condensed
  (SIL Open Font License, `fonts/OFL-Barlow.txt`), and Rubik for Arabic and Persian (`fonts/OFL-Rubik.txt`). `downloads/`: Clarus Mic 1.3 APK.

## Put it on Cloudflare

The site is at https://clarusmic.com. Its files are the `docs` folder of the public
`med-rami-dev/clarus-releases` repository, and a Cloudflare Worker named `clarus` serves that folder.

**To update the site**, copy everything in this folder into `docs` there, then commit and
push. Cloudflare publishes it by itself.

**To set it up the first time:**

1. In the Cloudflare dashboard, open **Workers & Pages**, create an application and connect
   it to `med-rami-dev/clarus-releases`. Project name `clarus`, production branch **main**,
   build command empty, preview builds off, and this deploy command:
   `npx wrangler deploy --name clarus --assets docs --compatibility-date 2026-12-01`
2. Open the Worker's domain settings and add `clarusmic.com` as a custom domain, then
   `www.clarusmic.com`. Cloudflare adds the DNS records itself.
3. Check that https://clarusmic.com/credit and https://clarusmic.com/privacy.html open.
4. Only then, forward the old address: in `clarus-releases` on GitHub, open
   **Settings > Pages** and set **Custom domain** to `clarusmic.com`. GitHub then sends
   visitors from https://med-rami-dev.github.io/clarus-releases/ to the new site. A warning
   there that the DNS check failed is expected, because the domain points at Cloudflare.
   GitHub adds a `docs/CNAME` file: keep it when you copy new files in.
5. Put https://clarusmic.com/privacy in Google Play as the privacy policy.

**Leave GitHub Pages switched on.** Copies of Clarus already installed open the credits page
at the old address, and would get a 404 without it.

Cloudflare serves `privacy.html` at `/privacy`, and so on; addresses with `.html` redirect.

**Every time you change a file in `js`, `css` or `i18n`**, raise the number in `?v=6` on the `js/`
and `css/` lines of all four pages (`?v=7`, and so on). Browsers keep the old files for a while,
and a new page with an old script can show some text in English.

## The download buttons

Open `index.html` and look for `const SITE` near the end:

- `repo`: the repository whose releases hold the Windows installer, now
  `med-rami-dev/clarus-releases` (the same one the app's updater uses). The page reads the
  version from GitHub each time, so you never edit it here. It shows that version on both
  **Download for Windows** buttons and in the Clarus for Windows card (with the release date
  and a What's new link), and the buttons download that release's
  `Clarus_<version>_x64-setup.exe`.
  - Only an app release counts: a tag like `v1.0.1` with a setup `.exe`, not a draft or
    pre-release. The `ai-voices` release is never shown as the app.
  - The release marked **Latest** wins. If that isn't an app release, the newest published
    app release is used.
  - The answer is kept in the visitor's browser for 5 minutes, so GitHub's limit of 60
    requests an hour per visitor is never reached. If GitHub can't be reached, the last
    answer is used; with none, the buttons open the Releases page and no version shows.
- `playUrl`: empty until Clarus Mic is live on Google Play. Paste the Play address there
  and the button changes from "Google Play · Soon" to "Get it on Google Play".
- `apkUrl`: the APK in `downloads/`. Set it to `""` to hide the button. The APK here is
  signed with the test key; if you keep this button, replace it with one signed by your
  own key. A phone with this APK must uninstall it before installing from Google Play.

## Credits on the page

The footer has only the VB-CABLE credit line and a link to `credit/`, which lists everything
else. When Clarus starts or stops using a project, update `credit/index.html`.

The picture of the caption box over a game in the Live AI section is an illustration made
with CSS, not a real game.

## Why it's still a plain static site

21st.dev components are React + Tailwind. Moving the site to a React build would add a build
step and a much bigger page for what are mostly CSS effects, and Cloudflare would need a
build command. So each component was rebuilt as plain CSS and JavaScript with the same look.
Every animation stops when the visitor's system asks for less motion, and the moving
background pauses once it scrolls out of view.
