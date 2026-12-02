# KuroCat — black-cat scroll page with a live 2.5D cat and a skin waterfall: build prompt

Rebuild the official site kurocat.cc (zh at `/`, en at `/en/`) as a scroll story about one object: the default skin, **经典小黑猫 / Classic Black Cat**, sitting on its cream keyboard. The cat is not an illustration. It is the real KuroCat renderer (`homepage/pet/renderer.js` + `spec.js`, driven by `web-pet.js`) drawing into one canvas on a fixed full-screen layer. As the page scrolls, that canvas glides between a pose per section and the cat acts out one feature per section. After the story, a waterfall wall streams every skin from the Skin Workshop as images, followed by download, FAQ and a closing.

The page is static HTML rendered by `scripts/homepage/build.py` from `template.html` + `zh.json` / `en.json` / `release.json`. Never hand-edit `homepage/index.html`. Everything below must be matched.

## 1. Assets

| Asset | File | Use |
|---|---|---|
| Live cat | `homepage/pet/{spec,renderer,web-pet}.js`, `pet/skins.json` (5 official skins; the dazed cat is left out on purpose) | The pinned, scroll-driven cat. Default skin `black`, eye theme `neonChartreuse`, keyboard theme `classicMilk`, white sticker outline on, `eyeScale: 1.14`. |
| Skin images | `homepage/assets/skins/<id>.webp` + `index.json` | Hero thumbnails, the skin wall, the closing cat. |
| Display font (Latin) | `assets/fonts/sour-gummy-900-latin(-ext).woff2` | Headlines, pills, buttons, CTA, price, ribbon. |
| Display font (Chinese) | `assets/fonts/zcool-kuaile-subset.woff2`, built from `scripts/homepage/fonts/ZCOOLKuaiLe-Regular.ttf` (OFL) | The same roles in Chinese. |

**Skin images are pre-rendered, never hand-drawn.** `node scripts/homepage/render-skins.mjs [--workshop ../KuroCat-Workshop]` does the following:
- Serves the workshop checkout and launches headless Chrome over the DevTools protocol (Node's built-in WebSocket, no Puppeteer).
- Draws every official skin and every `community/<slug>/skin.kurocat` at 720×640 with the real renderer.
- Cycles poses for variety (look left, look right, look up, asleep, typing). The black cat always gets the first pose.
- Trims the transparent margin with ImageMagick, then writes a WebP 480 px wide at quality 86.
- Writes a manifest `{id, title, titleEn?, author, official, tags?, body, w, h}`, official skins first, then community skins newest first.

Skins in the script's `EXCLUDE` set (currently `dazed-cat`) never reach the homepage. Renders use `eyeScale: 1.14` like the live cat. Rerun the script whenever the workshop gains skins, then run `build.py`. The live canvas resolution is `360×320 × RES`, where RES = clamp(ceil(dpr × 1.5), 2, 4), because the cat is scaled up to about 80% of the viewport height.

## 2. Fonts

| Role | Family | Notes |
|---|---|---|
| Display | `"Sour Gummy", "KuroKuaiLe"` 900 | Latin glyphs fall to Sour Gummy and CJK glyphs to KuaiLe (`unicode-range: U+2E80-FFFF`). `font-display: block`. |
| Body / UI | System stack: -apple-system, PingFang SC, Microsoft YaHei, Noto Sans SC… | Body copy stays on the system stack. |
| Data | ui-monospace | Key counter, file names, SHA-256, `#00FF00`. |

- KuaiLe has a single heavy cut. Declare it `font-weight: 100 900` so the browser never fakes bold, because faux bold smudges small button text.
- `build.py` subsets KuaiLe with fontTools to the characters of every display string. That covers headlines, pills, buttons, download titles, footer headings and `js.dl_for`, about 130 glyphs and 14 KB.
- Preload the Sour Gummy latin file and the KuaiLe subset.

## 3. Colour tokens (the cat's own colours)

| Token | Hex | Used for |
|---|---|---|
| `--stage` | `#C9F240` | The cat's eye colour, which is the page stage and body background. |
| `--stage-edge` | `#A8D21F` | Side vignettes (0–24% and 76–100% of width), `html` background. |
| glow | rgba(236,255,160,.95) → rgba(222,252,120,.55) at 30% → transparent at 70% | Soft centre glow behind the cat, per section. |
| `--ink` | `#161618` | The cat's fur: all text, dark pills, buttons, discs, footer. |
| `--ink-2` | `#33400F` | Secondary text on the stage (olive, never grey). |
| `--cream` | `#F7F6F0` | Keycap cream: ribbon, wave, light pills, cards, download/FAQ ground. |
| `--cream-lip` | `#D9D5C6` | Keycap bottom lip, dashed dividers. |
| `--amber` | `#F7B329` | The Enter key: the one hot accent (Enter keycap, star badge, "official" tag, closing CTA). |
| `--chroma` | `#00FF00` | Only the OBS green-screen panel. |

Selection is ink on stage, focus rings are 3 px ink (stage-coloured on the ink footer), and the scrollbar is ink on stage-edge.

## 4. Scaling system

Identical to the reference.
- Desktop unit: `--u = min(100vw/1440, 100vh/900)`.
- Small screens (below 820 px wide or aspect ratio below 4/5): `--u = min(100vw/390, 100vh/844)`.
- Story sections are `min-height: max(100vh, 620px)` on desktop and 560 px on small screens.
- Sections set no z-index, so their children share one stacking order:
  - section backgrounds
  - green-screen panel (1)
  - ribbon and wave (4)
  - orbit ring (5)
  - cat layer (fixed, 6)
  - text and UI (7)
  - nav (8)
  - drag handle (9)
- The wall head, download, FAQ, closing and footer sit at z 7, above the cat as it leaves.

## 5. Section backgrounds (seamless)

Each story section stacks the radial glow, the side vignette and a flat `--stage`.

| Section | Glow size | Glow centre |
|---|---|---|
| Hero | 48% 60% | 50% 50% |
| Typing | 44% 62% | 72% 58% |
| Hunting | 44% 60% | 28% 50% |
| Petting | 44% 62% | 72% 55% |
| OBS | 44% 62% | 30% 55% |

## 6. DOM and desktop layout (1440×900)

### Fixed cat layer
- `#catLayer`: position fixed, inset 0, z 6, overflow hidden, pointer-events none. It gets `.is-gone` (visibility hidden) once the cat is fully off screen.
- `#catPlace`: a 900×800 box (canvas aspect 9:8) holding the canvas `#livePetCanvas`.
- The canvas has pointer-events auto, so petting, scruff dragging, clicking keycaps on the drawn keyboard and global cursor gaze all keep working.

### Hero (`#top`, class `stagefade`)

**Nav** (absolute, top 36u, height 50u, side padding 56u):
- Left: the cat-head mark plus "KuroCat" in Sour Gummy 38u.
- Centre: two pills 50u tall, Sour Gummy 19u. "皮肤 / Skins" (cream, links to `#skins`) and "皮肤工坊 / Skin Workshop" (ink).
- Right: a language pill (cream, body 700 16u) and a 50u ink GitHub circle. The circle carries an amber star-count badge (live from the GitHub API, cached for 1 h, hidden until it loads).

**Headline** (`h1` with a visually hidden "KuroCat · " prefix):
- zh: "不只是 / 一只桌宠。" set as real vertical type (`writing-mode: vertical-rl`), 84u, at left 48u, top 150u. The second column is dropped 84u.
- en: "Not just / a desktop pet." at 76u, rotated −90° from left bottom, bottom 28vh.

**Floating keycaps** (buttons, `aria-hidden`; a click makes the cat tap a key):
- Style: cream gradient face, 22% radius, a 2 px ink edge, an inset bottom lip (9% of size) and a soft drop shadow.

| Keycap | Left | Top | Size | Rotation |
|---|---|---|---|---|
| Fn | 24% | 17% | 120u | −9° |
| F1 | 70% | 20% | 104u | 12° |
| ↵ (amber) | 74.5% | 42% | 112u | −6° |
| Esc | 20.5% | 50% | 98u | 16° |

Pressing the real Esc, Enter or F1 key flashes the matching keycap.

**Orbit ring and handle:**
- An ellipse 900u × 130u at left 50%, top 70%. Stroke rgba(22,22,24,.45), 1.6 px, non-scaling.
- A 38u ink drag handle 64u below the ring's centre. Dragging it sideways turns the cat's head (`look(yaw)`, 0.008 per px); arrow keys work too.

**Bottom left:**
- Five 64u skin thumbnails (cream, 16u radius, 3u border; the active one has an ink border) for black, siamese, orangeWhite, mackerel-tabby and xiao-douni. They use the `.pet-skin-chip` class, so web-pet switches the live cat.
- Under them: the active skin's name in bold plus the promise line, 16u.

**Bottom centre:**
- "免费 / Free" in display 88u at 86.5%.
- Under it, an ink pill with a blinking stage-coloured dot, the live `KEYS n` counter (mono, tabular figures) and "直接敲键盘试试 / just start typing".

**Bottom right:**
- Two 64u arrows at right 96u, top 74% (outline left, filled right) cycle through skins.
- OS chips "macOS / Windows / Linux" (radio group; the active chip is ink, preselected by OS detection).
- The ink CTA "免费下载 {OS} 版 / Download for {OS}" (Sour Gummy 26u, 64u tall). Its href follows the chip: the mac/win mirror file, or `#download` for Linux.

### Story sections

**Section copy (`.story`):**
- Position: top 54%, translateY −50%, width 560u. Left blocks sit at 64u, right blocks at 55%.
- h2: display 72u (zh 66u, line-height 1.12, `word-break: keep-all`; `build.py` inserts `<wbr>` after every "，").
- Paragraph: 19u, `--ink-2`.
- Then the action, and a mono meta line 14u.

| Section | Copy | Cat behaviour | Extra |
|---|---|---|---|
| Typing (`#features`) | "你敲哪个键，它就拍哪个键。", button "按任意键试玩" (4 s of auto-typing) | Typing loop, then holds 3 keys (hind foot) and 4 keys (tail) | **Ribbon**: viewBox 1440×260, path `M-260 70 C 120 30, 380 210, 760 190 S 1300 40, 1700 70` stroked cream 150. Text "敲一下，喵一下 · KuroCat · " ×5 on the path, ink display 76px (the ribbon is 260u tall). |
| Hunting | "晃一下鼠标，它就进入捕猎状态。" | Hunt energy plus a darting synthetic cursor until the real mouse moves | — |
| Petting | "摸摸头，或者拎起后颈。" + an aside "没人理它，它就团成球睡觉。" | petHead → scruff drag → sleep, looping | **Wave**: viewBox 1440×300, path `M-80 150 C 140 60, 330 40, 560 110 S 980 250, 1180 170 S 1420 40, 1540 80` stroked cream 130, round caps, bottom −150u (straddles the boundary). |
| Modes | "手柄、数位板、耳机，它都会。" + three ink-outline mode pills (active = ink) + a live mono line describing the mode | Auto-cycles gamepad → tablet → headphones every 5.2 s until a pill is clicked. Each switch plays a 620 ms squash-and-hop on the cat mount, and the prop swaps at 250 ms, hidden inside the hop. | — |
| OBS | "开播时，它是你的直播搭档。", button to `/obs-guide/` (copy on the left) | Typing | A `#00FF00` panel (left 50%, top 17%, 44% × 70%, radius 36u, ink inset ring, mono "#00FF00" label). The cat stands on it. |

### Skin wall (`#skins`)
- Head (two columns):
  - h2 "换一身毛色，还是那只猫。" at clamp(48px, 6.2vw, 92px).
  - Sub "{n} 款皮肤，官方原生和社区投稿都在这面墙上。点一只，去皮肤工坊带它回家。" (n comes from the manifest).
  - An ink "用照片捏一只你家的猫 ↗" button and a cream "逛社区皮肤广场 ↗" button.
- The cards are rendered server-side by `build.py` as a plain `<ul>`, so the page works without JS.
- Card:
  - Cream, radius 26px, 18/16/14 padding, a soft olive shadow; the skin image at natural aspect.
  - A dashed divider, then a dot in the skin's body colour, the title (700), the author (muted) and an amber "官方" tag on official skins.
  - Links to `https://workshop.kurocat.cc/#plaza`.
  - Hover: lift 6px, rotate −1°; the image scales 1.06 with a soft spring.
- **Waterfall (JS):**
  - Split the cards into columns by width: 6 (≥1280), 5, 4, 3 or 2 (<520). Each card goes to the shortest column by aspect.
  - Duplicate each column (`aria-hidden`, `tabindex -1`) so the loop is seamless.
  - The viewport is `clamp(640px, 125vh, 1240px)`, overflow hidden, masked to transparent over the top and bottom 9%.
  - Columns alternate direction at 16–28 px/s. Scroll speed adds up to ×7 boost, eased with 1 − exp(−dt × 4).
  - A column pauses on hover; all columns pause while a card has keyboard focus.
  - The loop only runs while the wall is on screen.

### Download, FAQ, closing, footer
- **Download:** cream ground, top radius 56px, pulled up 56px over the wall.
  - Three white panels (macOS universal, Windows x64, Linux/UOS with an x86_64/ARM64 tab).
  - Each panel shows file name and size (mono), a mirror download button, a GitHub link, collapsible SHA-256 with a copy button (toast on copy) and an install note.
  - The detected OS panel gets a 3 px ink ring, a "你的系统" stage-coloured tag and a stage-coloured button label.
- **FAQ:** cream; a sticky side heading plus `<details>` rows under a 2 px ink rule. The same list feeds the FAQPage JSON-LD.
- **Closing:** the stage with a glow; the black cat image (drop shadow) beside "现在，把它领回家。", an amber download button and a GitHub link.
- **Footer:** ink; the privacy pledge, four link columns (stage-coloured display headings), the reward dialog.
- Removed on purpose: the 3D NKRO keyboard, the native/size section, the open-source section and the float dock.

## 7. The cat's poses (scroll-scrubbed)

x and y are the canvas box centre as a fraction of the viewport, h is its height as a fraction of viewport height, and r is roll in degrees.

| Anchor | Desktop x | y | h | r | Small x | y | h | r |
|---|---|---|---|---|---|---|---|---|
| Hero | .50 | .50 | .58 | 0 | .58 | .43 | .30 | 0 |
| Typing | .71 | .56 | .80 | 3 | .52 | .73 | .34 | 3 |
| Hunting | .29 | .53 | .70 | −4 | .48 | .73 | .33 | −3 |
| Petting | .71 | .57 | .74 | 5 | .52 | .74 | .34 | 4 |
| Modes | .29 | .55 | .72 | −3 | .50 | .75 | .33 | −2 |
| OBS | .72 | .54 | .60 | 0 | .50 | .76 | .30 | 0 |

**Scroll mapping, every frame (one rAF loop):**
1. Read the section tops; find segment i and u = (scrollY − top[i]) / (top[i+1] − top[i]).
2. Compute k = easeInOutCubic(clamp((u − .04) / .68)) and interpolate the pose by k.
3. Past the OBS section's top, subtract (scrollY − top) / innerHeight from y so the cat scrolls away with the page.
4. Damp the displayed pose toward the target by 1 − exp(−dt × 7.5), with dt capped at 0.05.
5. Apply `translate3d(x·vw − 450, y·vh − 400) scale(h·vh/800) rotate(r)` to `#catPlace`.
6. The active step is the segment's later section once k > .5. A step change clears the previous step's timers and starts the new behaviour.
7. Everything is scrubbed, so scrolling up replays it in reverse.

## 7b. How the live cat moves (must feel like the native app)

- **Springs, not lerps.** Head yaw and pitch, head tilt, body tilt and eye gaze are semi-implicit springs integrated in two substeps, using the native CatPhysics constants:
  - head: stiffness 88 + 75·hunt, damping 14.5 + 4.5·hunt
  - tilt: 130 / 16
  - eyes: 210 + 80·hunt / 21, leading the head at 0.88 / 0.85 of the target
  - tilt target = 0.45·bodyTilt + yaw·(0.11 + 0.05·hunt) − 0.04·yaw·pitch (+ music sway)
- **Resident hunting mode.** `huntIntensity` is held at 1 (round pupils with catch-lights, a livelier tail) whenever the cat is not being lifted. A real mouse shake still adds the crouch. The dizzy easter egg listens only to real shaking (`state.huntLocked` / `state.shakeHunt`).
- **Bigger eyes.** `drawScene(..., { eyeScale: 1.14 })` scales both eyes about their centres.
- **Little life signs.** Random ear twitches every 2.4–6.6 s. Fast cursor sweeps kick the tail flick spring and raise tail agility.
- **No yawning.** The open-mouth yawn is removed from the renderer; `yawnAmount` stays 0, and the cat goes straight to the curled sleep.
- **Modes** (ported from the native renderer):

| Mode | What the cat does |
|---|---|
| `gamepad` | Keyboard and mouse disappear. The pad (Xbox, PlayStation and Switch artwork from `KuroRig.gamepadShapes`, cycling per visit) floats at y 174 with sway, recoil and tilt. The paws grip it at `gamepadPaw()`, the tail coils round it like a cable (back pass behind the pad, front coils over it) and pressed buttons pop badges. A demo input taps face buttons on a loose beat and sways the left stick; the head follows the stick. |
| `tablet` | Tablet and stylus replace the mouse. The left paw holds the pen and draws a trail; the head follows the nib. |
| `music` | Headphones fade in (ease 3.2 in, 2.0 out). Three notes drift up from the cups, the accent ring pulses on a ~112 BPM beat, and the head nods (0.14·\|sin\|) and sways (0.068·sin(φ/2)). Typing still works while it listens. |

## 8. Opening (once on load; failsafe in the head script after 4 s)

The head script adds `html.intro` unless reduced motion is on.

| Time (s) | Element | Motion |
|---|---|---|
| 0 → 0.48 | Hero | opacity 0 → 1, blur 24px → 0, ease-out (WAAPI, then the `stagefade` class is removed) |
| 0.30 → 1.05 | Live cat | Rises from 0.95 viewport heights below its pose, easeOutCubic |
| 0.35 → 0.80 | Nav, headline, ring, handle, thumbs, promise, arrows, chips, CTA | opacity 0 → 1, .45s ease-out |
| 0.70 → 1.25 | Four keycaps | opacity (.4s) and scale .6 → 1 (.55s cubic-bezier(.34,1.56,.64,1)), staggered 80ms |
| 1.15 → 1.65 | "免费" | Rises 40u and fades in |
| 1.25 → 1.75 | KEYS pill | The same, 0.1s later |

## 9. Other motion and interactions
- **Ribbon marquee:** after fonts load, phrase length = computed text length ÷ 5; startOffset −= 70 px/s, wrapped.
- **Section reveals:** h2, paragraph, action and meta start at opacity 0, 26u down, blur 8px. At 45% visibility (IntersectionObserver, once) they settle over 1s ease-out-expo, staggered 0 / .12 / .24 / .36s.
- **States:** thumbs and OS chips are single-select radios; arrows wrap. Buttons, pills and the CTA scale 1.04 on hover over .5s cubic-bezier(.22,1,.36,1).

## 10. Small screens (below 820 px or aspect below 4/5; units of the 390×844 frame)
- **Nav:** top 18u, 36u tall; logo 22u; only the "皮肤" pill in the centre; language pill and 30u GitHub circle.
- **Headline:** zh vertical 46u at top 80u, left 18u; en 44u.
- **Keycaps:**

| Keycap | Left | Top | Size |
|---|---|---|---|
| Fn | 42% | 12% | 60u |
| F1 | 78% | 14% | 54u |
| ↵ | 80% | 33% | 52u |
| Esc | 52% | 26% | 50u |

- **Ring and handle:** ring 300u × 56u at left 58%, top 56%; handle 28u.
- **Price:** "免费" 46u at left 22%, top 66%; KEYS pill under it.
- **Bottom left:** thumbs 50u at top 76%; promise 11.5u, 170u wide.
- **Bottom right:** arrows 40u, chips 30u, CTA 44u tall, pinned to the bottom right.
- **Story copy:** full width between 22u insets from top 100–120u. h2 36u, paragraph 14.5u, button 46u. Meta hidden. The cat sits in the lower half.
- **Ribbon and wave:** ribbon 80u tall, wave 100u tall. Green screen 84% × 38% at top 56%.
- **Rest of the page:** wall in 2 columns (authors hidden); download, FAQ and closing single column; footer 2 columns.

## 11. Reduced motion
No intro and no reveals: everything is visible at once. Then:
- The cat snaps between poses with no easing.
- The ribbon stands still.
- The wall renders as a static masonry list with no clipping.
- The cat still changes pose and behaviour per section.

## 12. Acceptance checklist
- The black cat is the default and renders crisp at 1440×900, 768×1024 and 390×844.
- Load order: stage blur-in, cat rising, UI, keycap pop, "免费" last.
- Scrolling glides the cat centre → big right → left → right → left (modes) → right onto the green screen, then away. It fully reverses on scroll up, and the story text always sits above the cat.
- Typing anywhere makes the cat tap and the KEYS counter rise. Thumbs and arrows change skin; the handle turns the head; keycaps tap.
- The ribbon text flows along its curve; the wave straddles the petting/OBS boundary.
- The wall shows every skin in the manifest, streams in alternating columns, pauses on hover and focus, and links to the plaza.
- The OS chip changes the CTA target; SHA copy works; FAQ JSON-LD matches the visible FAQ.
- No seams between sections; nothing overflows at the three sizes; no console exceptions.
