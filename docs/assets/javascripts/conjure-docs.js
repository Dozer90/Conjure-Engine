/* Readable UI helpers; disclosure controls themselves use native HTML. */
"use strict";

function addCopyButtons() {
    document.querySelectorAll("pre > code").forEach((code) => {
        if (code.parentElement.parentElement.querySelector(".md-clipboard, .copy-code")) {
            return;
        }
        const button = document.createElement("button");
        button.type = "button";
        button.className = "copy-code";
        button.textContent = "Copy";
        button.setAttribute("aria-label", "Copy code");
        button.addEventListener("click", async () => {
            try {
                await navigator.clipboard.writeText(code.textContent);
                button.textContent = "Copied";
            } catch {
                button.textContent = "Select code to copy";
            }
        });
        code.parentElement.appendChild(button);
    });
}

/* -------------------------------------------------------------------------------------------------------------------
   Storage that may be blocked (private windows, strict settings): every read and write is optional.
   ------------------------------------------------------------------------------------------------------------------ */

function readStored(storage, key) {
    try {
        return window[storage].getItem(key);
    } catch {
        return null;
    }
}

function writeStored(storage, key, value) {
    try {
        window[storage].setItem(key, value);
    } catch {
        // Blocked storage: the choice lasts for this page only.
    }
}

/* -------------------------------------------------------------------------------------------------------------------
   The title bar's ribbons (partials/header.html): three translucent bands drifting right like floating honey.

   Every wave travels right (its phase is k x - speed t), each ribbon at its own pace, slowest at the back and fastest
   in front (about 15, 25 and 37px a second), and each part of a ribbon a little faster or slower than the rest, so the
   shape never repeats. Coordinates are those of the SVG's 1440 x 141 view box.
     waves:      [amplitude, wavelength, speed, phase]; speeds in radians per second (0.135 at 1160px is 25px/s).
     thick:      the mean half width and two slow swells of [share, wavelength, speed, phase]; the shares add up to
                 0.32, so a ribbon is never thinner than 68% of its mean and its edges never meet.
     strandWave: the typical wavelength of the six fine strands weaving across the ribbon.
     flap:       [share, wavelength, period in seconds, phase] of two waves rising and falling in place, so the
                 ribbon waves like cloth as it drifts; the shares add up to 0.4 of its main swing.
   ------------------------------------------------------------------------------------------------------------------ */

const TAU = Math.PI * 2;
const RIBBON_SHAPES = [
    {
        base: 70, sway: 0.028, waves: [[52, 920, 0.103, 0], [7.5, 448, 0.258, 1.7]],
        thick: { mean: 34, swells: [[0.22, 900, 0.117, 0.5], [0.1, 1300, 0.097, 0]] },
        strandWave: 700, flap: [[0.25, 1300, 7, 0.4], [0.15, 700, 10, 2.1]]
    },
    {
        base: 76, sway: 0.042, waves: [[46, 1160, 0.135, 2], [8.75, 512, 0.380, 0]],
        thick: { mean: 26, swells: [[0.22, 1000, 0.181, 0], [0.1, 1500, 0.138, 1]] },
        strandWave: 820, flap: [[0.25, 1500, 8.5, 1.2], [0.15, 800, 6, 0.3]]
    },
    {
        base: 62, sway: 0.056, waves: [[50, 1400, 0.166, 4], [5, 400, 0.679, 0]],
        thick: { mean: 19, swells: [[0.22, 800, 0.315, 1], [0.1, 1200, 0.242, 2]] },
        strandWave: 600, flap: [[0.25, 1200, 6.5, 2.6], [0.15, 650, 9.5, 1]]
    }
];
// Of each ribbon's six strands, three are full strength, two half and one faint (their paths' opacities).
const STRAND_TIERS = ["strands", "strandsHalf", "strands", "strandsFaint", "strandsHalf", "strands"];
const RIBBON_PARTS = ["band", "top", "bottom", "strands", "strandsHalf", "strandsFaint"];
const MOTION_KEY = "conjure-docs-motion";
const RIBBON_CLOCK_KEY = "conjure-docs-ribbon-clock";

function seededRandom(seed) {
    let state = seed;
    return () => {
        state = (state * 16807) % 2147483647;
        return (state - 1) / 2147483646;
    };
}

function flowSpeed(shape) {
    return shape.waves[0][2] * shape.waves[0][1] / TAU;
}

function ribbonAt(shape, index, x, t) {
    const swell = 0.9 + 0.1 * Math.sin(shape.sway * t + index * 2.1);
    let y = shape.base;
    for (const wave of shape.waves) {
        y += wave[0] * swell * Math.sin(TAU * x / wave[1] - wave[2] * t + wave[3]);
    }
    for (const flap of shape.flap) {
        y += flap[0] * shape.waves[0][0] * Math.sin(TAU * (x - 5 * t) / flap[1] + flap[3])
            * Math.sin(TAU * t / flap[2] + 1.7 * flap[3]);
    }
    let share = 1;
    for (const swellWave of shape.thick.swells) {
        share += swellWave[0] * Math.sin(TAU * x / swellWave[1] - swellWave[2] * t + swellWave[3]);
    }
    return { y: y, half: shape.thick.mean * share };
}

/* Each strand runs on its own lane: its own wavelength (75-135% of the ribbon's), reach across the band and speed
   along the ribbon (half to twice the ribbon's drift), so the crossings keep changing. Seeded: every load is alike. */
function strandLanes() {
    const random = seededRandom(11);
    return RIBBON_SHAPES.map((shape, index) => {
        const lanes = [];
        for (let k = 0; k < 6; k++) {
            const wavelength = shape.strandWave * (0.75 + random() * 0.6);
            lanes.push({
                wavelength: wavelength,
                speed: TAU * flowSpeed(shape) * (0.5 + random() * 1.5) / wavelength,
                reach: 0.62 + random() * 0.3,
                phase: random() * TAU,
                tier: STRAND_TIERS[(k + 2 * index) % STRAND_TIERS.length]
            });
        }
        return lanes;
    });
}

/* A fixed scatter of sparkles: each rides one ribbon a little faster than the ribbon, at its own height across the
   band, and twinkles on its own clock. */
function sparkleScatter() {
    const random = seededRandom(7);
    const sparkles = [];
    for (let n = 0; n < 34; n++) {
        sparkles.push({
            ribbon: n % 3,
            x0: random() * 1640,
            pace: 1.15 + random() * 0.5,
            across: random() * 1.6 - 0.8,
            period: 2.4 + random() * 3.2,
            phase: random() * TAU,
            size: 1.2 + random() * 1.4
        });
    }
    return sparkles;
}

/* Catmull-Rom through the points, written as one C then S segments (its tangents are symmetric, so S fits). */
function smoothPath(points) {
    const control = (i, sign) => {
        const previous = points[Math.max(i - 1, 0)];
        const next = points[Math.min(i + 1, points.length - 1)];
        return [points[i][0] + sign * (next[0] - previous[0]) / 6, points[i][1] + sign * (next[1] - previous[1]) / 6];
    };
    const pair = (point) => point[0].toFixed(1) + " " + point[1].toFixed(1);
    let path = "M" + pair(points[0]) + "C" + pair(control(0, 1)) + " " + pair(control(1, -1)) + " " + pair(points[1]);
    for (let i = 2; i < points.length; i++) {
        path += "S" + pair(control(i, -1)) + " " + pair(points[i]);
    }
    return path;
}

function dotPath(x, y, radius) {
    const r = radius.toFixed(2);
    return "M" + (x - radius).toFixed(1) + " " + y.toFixed(1) + "a" + r + " " + r + " 0 1 0 " + (2 * radius).toFixed(2)
        + " 0a" + r + " " + r + " 0 1 0 " + (-2 * radius).toFixed(2) + " 0Z";
}

function ribbonFrame(t, lanes, sparkles) {
    const xs = [];
    for (let i = 0; i <= 24; i++) {
        xs.push(-80 + i * 1640 / 24);
    }
    const ribbons = RIBBON_SHAPES.map((shape, index) => {
        const top = [];
        const bottom = [];
        const strands = lanes[index].map(() => []);
        for (const x of xs) {
            const at = ribbonAt(shape, index, x, t);
            top.push([x, at.y - at.half]);
            bottom.push([x, at.y + at.half]);
            lanes[index].forEach((lane, k) => {
                strands[k].push([x, at.y + lane.reach * at.half
                    * Math.sin(TAU * x / lane.wavelength - lane.speed * t + lane.phase)]);
            });
        }
        const topPath = smoothPath(top);
        const parts = {
            band: topPath + "L" + smoothPath(bottom.slice().reverse()).slice(1) + "Z",
            top: topPath,
            bottom: smoothPath(bottom),
            strands: "",
            strandsHalf: "",
            strandsFaint: ""
        };
        strands.forEach((points, k) => {
            parts[lanes[index][k].tier] += smoothPath(points);
        });
        return parts;
    });
    // Sparkles pop in and out (the square of the positive half of a sine), so about a third show at once.
    let core = "";
    let halo = "";
    for (const sparkle of sparkles) {
        const glow = Math.sin(TAU * t / sparkle.period + sparkle.phase);
        if (glow <= 0.05) {
            continue;
        }
        const shape = RIBBON_SHAPES[sparkle.ribbon];
        const x = ((sparkle.x0 + flowSpeed(shape) * sparkle.pace * t) % 1640 + 1640) % 1640 - 80;
        const at = ribbonAt(shape, sparkle.ribbon, x, t);
        const y = at.y + at.half * (sparkle.across + 0.12 * Math.sin(0.6 * t + sparkle.phase));
        const radius = sparkle.size * glow * glow;
        core += dotPath(x, y, radius);
        halo += dotPath(x, y, radius * 3.2);
    }
    return { ribbons: ribbons, sparkCore: core || "M0 0", sparkHalo: halo || "M0 0" };
}

/* Animated unless the reader switched it off here before, or their system asks for reduced motion. */
function motionWanted() {
    const saved = readStored("localStorage", MOTION_KEY);
    if (saved === "on" || saved === "off") {
        return saved === "on";
    }
    return !(window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches);
}

function startRibbons() {
    const svg = document.querySelector(".doc-ribbons");
    if (!svg) {
        return;
    }
    const paths = RIBBON_SHAPES.map((_, index) => {
        const byPart = {};
        for (const part of RIBBON_PARTS) {
            byPart[part] = svg.querySelector('[data-ribbon="' + index + '"][data-part="' + part + '"]');
        }
        return byPart;
    });
    const sparkCore = svg.querySelector('[data-part="sparkCore"]');
    const sparkHalo = svg.querySelector('[data-part="sparkHalo"]');
    const lanes = strandLanes();
    const sparkles = sparkleScatter();
    const draw = (t) => {
        const frame = ribbonFrame(t, lanes, sparkles);
        frame.ribbons.forEach((parts, index) => {
            for (const part of RIBBON_PARTS) {
                if (paths[index][part]) {
                    paths[index][part].setAttribute("d", parts[part]);
                }
            }
        });
        if (sparkCore && sparkHalo) {
            sparkCore.setAttribute("d", frame.sparkCore);
            sparkHalo.setAttribute("d", frame.sparkHalo);
        }
    };
    // The drift carries on from page to page within a visit: the clock is the time it has run, kept per tab.
    const stored = parseFloat(readStored("sessionStorage", RIBBON_CLOCK_KEY));
    let elapsed = Number.isFinite(stored) ? stored : 8;
    let startedAt = 0;
    let request = 0;
    let lastDrawn = 0;
    const now = () => elapsed + (request ? (performance.now() - startedAt) / 1000 : 0);
    const tick = (time) => {
        request = requestAnimationFrame(tick);
        // About 30 frames a second is plenty for a slow drift and halves the work.
        if (time - lastDrawn < 33) {
            return;
        }
        lastDrawn = time;
        draw(now());
    };
    const button = document.querySelector(".doc-motion");
    const setMotion = (on) => {
        if (on && !request) {
            startedAt = performance.now();
            request = requestAnimationFrame(tick);
            if (svg.unpauseAnimations) {
                svg.unpauseAnimations();
            }
        } else if (!on && request) {
            elapsed = now();
            cancelAnimationFrame(request);
            request = 0;
            if (svg.pauseAnimations) {
                svg.pauseAnimations();
            }
            draw(elapsed);
        } else if (!on && svg.pauseAnimations) {
            svg.pauseAnimations();
        }
        if (button) {
            button.setAttribute("aria-pressed", on ? "true" : "false");
            button.title = on ? "Header animation on: click for a still header"
                : "Header animation off: click to animate";
            button.setAttribute("aria-label", "Animated header");
        }
    };
    window.addEventListener("pagehide", () => {
        writeStored("sessionStorage", RIBBON_CLOCK_KEY, String(now()));
    });
    draw(elapsed);
    setMotion(motionWanted());
    if (button) {
        button.hidden = false;
        button.addEventListener("click", () => {
            const on = button.getAttribute("aria-pressed") !== "true";
            writeStored("localStorage", MOTION_KEY, on ? "on" : "off");
            setMotion(on);
        });
    }
}

/* -------------------------------------------------------------------------------------------------------------------
   The peak under the tabs: it sits under the open tab in that set's colour, slides under the tab beneath the pointer
   at 75% height in that tab's colour, and returns when the pointer leaves.
   ------------------------------------------------------------------------------------------------------------------ */

const TAB_COLOURS = { api: "#5cb8ff", handbook: "#ffa800" };

function placeTabPeak() {
    const list = document.querySelector(".md-tabs__list");
    if (!list) {
        return;
    }
    const links = Array.from(list.querySelectorAll(".md-tabs__link"));
    const active = list.querySelector(".md-tabs__item--active > .md-tabs__link");
    const svgNamespace = "http://www.w3.org/2000/svg";
    const peak = document.createElementNS(svgNamespace, "svg");
    peak.setAttribute("class", "doc-tab-peak");
    peak.setAttribute("viewBox", "0 0 127 16");
    peak.setAttribute("preserveAspectRatio", "none");
    peak.setAttribute("aria-hidden", "true");
    const shape = document.createElementNS(svgNamespace, "path");
    shape.setAttribute("d", "m0 16c46.95 0 64-16 64-16 0 0 16.78 16 63 16-5.13 0-121.79 0-127 0z");
    peak.appendChild(shape);
    const colour = (link) => TAB_COLOURS[link.dataset.docTab] || "#ffffff";
    const move = (link) => {
        if (!link || !link.offsetWidth) {
            peak.style.visibility = "hidden";
            return;
        }
        const scale = link === active ? 1 : 0.75;
        peak.style.visibility = "visible";
        peak.style.left = (link.offsetLeft + link.offsetWidth / 2) + "px";
        peak.style.transform = "translateX(-50%) scaleY(" + scale + ")";
        shape.style.fill = colour(link);
    };
    const rest = () => move(active);
    // Placing the peak (first, and again once the fonts settle or the window resizes) never animates: only a move
    // between tabs slides. Otherwise it would sweep in from the left on every page.
    const settle = () => {
        peak.classList.remove("doc-tab-peak--live");
        rest();
        peak.getBoundingClientRect();
        requestAnimationFrame(() => peak.classList.add("doc-tab-peak--live"));
    };
    rest();
    list.appendChild(peak);
    settle();
    links.forEach((link) => {
        link.addEventListener("mouseenter", () => move(link));
        link.addEventListener("focus", () => move(link));
        link.addEventListener("blur", rest);
    });
    list.addEventListener("mouseleave", rest);
    window.addEventListener("resize", settle);
    if (document.fonts && document.fonts.ready) {
        document.fonts.ready.then(settle);
    }
}

/* -------------------------------------------------------------------------------------------------------------------
   The contents panel folds away to a thin strip down its left edge, and the text column takes the space. The choice
   is kept for later pages.
   ------------------------------------------------------------------------------------------------------------------ */

const CONTENTS_KEY = "conjure-docs-contents";

function addContentsEdge() {
    const sidebar = document.querySelector(".md-sidebar--secondary");
    if (!sidebar || sidebar.hidden || !sidebar.querySelector(".md-nav--secondary .md-nav__list")) {
        return;
    }
    const edge = document.createElement("button");
    edge.type = "button";
    edge.className = "doc-contents-edge";
    edge.innerHTML = '<svg width="10" height="10" viewBox="0 0 10 10" aria-hidden="true">'
        + '<path d="M6.5 2L3.5 5l3 3" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" '
        + 'stroke-linejoin="round"></path></svg>';
    const show = (open) => {
        document.body.classList.toggle("doc-contents-folded", !open);
        edge.setAttribute("aria-expanded", open ? "true" : "false");
        edge.setAttribute("aria-label", open ? "Hide the table of contents" : "Show the table of contents");
    };
    edge.addEventListener("click", () => {
        const open = document.body.classList.contains("doc-contents-folded");
        writeStored("localStorage", CONTENTS_KEY, open ? "open" : "folded");
        show(open);
    });
    sidebar.prepend(edge);
    show(readStored("localStorage", CONTENTS_KEY) !== "folded");
}

/* -------------------------------------------------------------------------------------------------------------------
   The side menu. Each page carries only its own branch of the menu (navigation.prune keeps the site small): every
   other group is a plain link to its first page. The build writes the whole menu once (assets/navigation.json,
   tools/docs_site.py), and this swaps each such group in the open tab for its full, collapsed version, matched by
   its place in the navigation (data-doc-nav), so every group drops down. Other tabs stay links, as Material
   leaves them in the narrow-screen menu. Without the file or this script, the pruned menu still works.
   ------------------------------------------------------------------------------------------------------------------ */

const SCRIPT_URL = document.currentScript ? document.currentScript.src : "";

async function completeNavigation() {
    // "__nav_3_1_2" sits two levels inside tab 3; "__nav_3" is a tab of its own.
    const pruned = Array.from(document.querySelectorAll(".md-nav--primary li.md-nav__item--pruned[data-doc-nav]"))
        .filter((item) => item.dataset.docNav.split("_").length > 4);
    if (!SCRIPT_URL || !pruned.length) {
        return;
    }
    let html;
    try {
        const response = await fetch(new URL("../navigation.json", SCRIPT_URL));
        if (!response.ok) {
            return;
        }
        html = (await response.json()).html;
    } catch {
        return;
    }
    const menu = new DOMParser().parseFromString(html, "text/html");
    const siteRoot = new URL("../../", SCRIPT_URL);
    for (const item of pruned) {
        const full = menu.querySelector('li[data-doc-nav="' + item.dataset.docNav + '"]');
        if (!full) {
            continue;
        }
        full.querySelectorAll("a[href]").forEach((link) => {
            link.setAttribute("href", new URL(link.getAttribute("href"), siteRoot).href);
        });
        item.replaceWith(document.importNode(full, true));
    }
}

/* The title bar and contents panel start as soon as the page is parsed, so the ribbons never flash in late; copy
   buttons wait for the full load, after Material has added its own. */
function startPage() {
    startRibbons();
    placeTabPeak();
    addContentsEdge();
    completeNavigation();
}

if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", startPage, {
        once: true
    });
} else {
    startPage();
}

if (document.readyState === "complete") {
    addCopyButtons();
} else {
    window.addEventListener("load", addCopyButtons, {
        once: true
    });
}
