// pixel.js — shared helpers for docs/architecture.html and docs/presentation.html
//  * Tidbyt-style 64x32 LED screen mockups with a 3x5 pixel font (mirrors core/ui font)
//  * Tiny sequence-diagram renderer (inline SVG)
// No dependencies; works from file://.
(function () {
  "use strict";
  const log = (...a) => console.log("[pixel.js]", ...a);

  // 3x5 font: each glyph = 5 rows, each row a 3-bit mask (4=left,2=mid,1=right).
  const FONT = {
    A:[2,5,7,5,5],B:[6,5,6,5,6],C:[3,4,4,4,3],D:[6,5,5,5,6],E:[7,4,6,4,7],F:[7,4,6,4,4],
    G:[3,4,5,5,3],H:[5,5,7,5,5],I:[7,2,2,2,7],J:[1,1,1,5,2],K:[5,5,6,5,5],L:[4,4,4,4,7],
    M:[5,7,7,5,5],N:[5,7,7,7,5],O:[2,5,5,5,2],P:[6,5,6,4,4],Q:[2,5,5,7,3],R:[6,5,6,5,5],
    S:[3,4,2,1,6],T:[7,2,2,2,2],U:[5,5,5,5,7],V:[5,5,5,5,2],W:[5,5,7,7,5],X:[5,5,2,5,5],
    Y:[5,5,2,2,2],Z:[7,1,2,4,7],
    "0":[7,5,5,5,7],"1":[2,6,2,2,7],"2":[6,1,2,4,7],"3":[6,1,2,1,6],"4":[5,5,7,1,1],
    "5":[7,4,6,1,6],"6":[3,4,7,5,7],"7":[7,1,2,2,2],"8":[7,5,7,5,7],"9":[7,5,7,1,6],
    " ":[0,0,0,0,0],".":[0,0,0,0,2],":":[0,2,0,2,0],"-":[0,0,7,0,0],"?":[6,1,2,0,2],
    "!":[2,2,2,0,2],"/":[1,1,2,4,4],">":[4,2,1,2,4],"<":[1,2,4,2,1],"'":[2,2,0,0,0],
    "_":[0,0,0,0,7],"(":[1,2,2,2,1],")":[4,2,2,2,4],"=":[0,7,0,7,0],"+":[0,2,7,2,0],
    "*":[0,5,2,5,0],"#":[5,7,5,7,5],",":[0,0,0,2,4],"&":[2,5,2,5,3]
  };

  // Sprites: rows of chars, palette keys -> colors. '.' = off.
  const SPRITES = {
    spark:  ["...o...","o..o..o",".o.o.o.","ooooooo",".o.o.o.","o..o..o","...o..."],
    cross:  ["b...b",".b.b.","..b..",".b.b.","b...b"],
    circle: [".rrr.","r...r","r...r","r...r",".rrr."],
    tri:    ["..g..",".g.g.","g...g","ggggg"],
    square: ["ppppp","p...p","p...p","p...p","ppppp"],
    check:  [".....g","....gg","g..gg.","gggg..",".gg..."],
    pad:    [".wwwwwwwww.","wwbwwwwwgww","wbbbwwwrwpw","wwbwwwwwyww","wwwwwwwwwww","ww.......ww"],
    bang:   ["mm","mm","mm","..","mm"],
    gear:   [".y.y.","yyyyy","yy.yy","yyyyy",".y.y."]
  };
  const PAL = { o:"#ff8a3d", b:"#5aa9ff", r:"#ff5a6a", g:"#3ddc84", p:"#ff6fd8", w:"#d8d8e0",
                y:"#ffd23d", m:"#ff3dc8" };

  function Screen(canvas, opts) {
    opts = opts || {};
    const W = 64, H = 32, S = opts.scale || 8;
    canvas.width = W * S; canvas.height = H * S;
    canvas.style.width = "100%"; canvas.style.maxWidth = (W * S) + "px";
    canvas.style.imageRendering = "pixelated";
    const ctx = canvas.getContext("2d");
    let fb = new Array(W * H).fill(null);
    const api = {
      W, H,
      clear() { fb = new Array(W * H).fill(null); return api; },
      px(x, y, c) { if (x >= 0 && y >= 0 && x < W && y < H) fb[y * W + x] = c; return api; },
      rect(x, y, w, h, c) { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) api.px(x + i, y + j, c); return api; },
      hline(x, y, w, c) { return api.rect(x, y, w, 1, c); },
      text(x, y, s, c) {
        String(s).toUpperCase().split("").forEach((ch, k) => {
          const g = FONT[ch] || FONT["?"];
          g.forEach((row, j) => { for (let i = 0; i < 3; i++) if (row & (4 >> i)) api.px(x + k * 4 + i, y + j, c); });
        });
        return api;
      },
      textWidth(s) { return String(s).length * 4 - 1; },
      center(y, s, c) { return api.text(Math.floor((W - api.textWidth(s)) / 2), y, s, c); },
      sprite(x, y, name, color) {
        (SPRITES[name] || []).forEach((row, j) => row.split("").forEach((ch, i) => {
          if (ch !== ".") api.px(x + i, y + j, color || PAL[ch] || ch);
        }));
        return api;
      },
      draw() {
        ctx.fillStyle = "#050507"; ctx.fillRect(0, 0, W * S, H * S);
        for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
          const c = fb[y * W + x];
          ctx.fillStyle = c || "#121218";
          ctx.beginPath();
          ctx.arc(x * S + S / 2, y * S + S / 2, S * 0.42, 0, Math.PI * 2);
          ctx.fill();
          if (c) { ctx.globalAlpha = 0.18; ctx.beginPath(); ctx.arc(x * S + S / 2, y * S + S / 2, S * 0.62, 0, Math.PI * 2); ctx.fill(); ctx.globalAlpha = 1; }
        }
        return api;
      }
    };
    return api;
  }

  // Canonical mockups — keep in sync with src/core/ui views.
  const VIEWS = {
    boot(s, t) {
      s.sprite(28, 6, "spark");
      s.center(18, "CLAUDE", "#ff8a3d");
      s.center(25, "TIDBYT", "#888");
      const n = (t >> 2) % 4; for (let i = 0; i < 3; i++) s.px(29 + i * 3, 31, i < n ? "#ff8a3d" : "#333");
    },
    network(s) {
      s.text(1, 1, "WIFI OK", "#3ddc84");
      s.text(1, 9, "192.168.", "#d8d8e0"); s.text(1, 15, "1.42", "#d8d8e0");
      s.text(1, 25, "CLAUDE-", "#666");
      // stylised QR block (mockup only; device renders a real QR v1)
      const q = [0x7f,0x41,0x5d,0x5d,0x5d,0x41,0x7f];
      for (let j = 0; j < 21; j++) for (let i = 0; i < 21; i++) {
        let on = ((i * 7 + j * 13 + i * j) % 5) < 2;
        const fin = (fx, fy) => i >= fx && i < fx + 7 && j >= fy && j < fy + 7 && (q[j - fy] >> (6 - (i - fx))) & 1;
        if ((i < 7 && j < 7) || (i > 13 && j < 7) || (i < 7 && j > 13)) on = fin(i < 7 ? 0 : 14, j < 7 ? 0 : 14);
        s.px(41 + i, 5 + j, on ? "#fff" : null);
      }
    },
    pairing(s, t) {
      s.sprite(26, 3, "pad");
      s.center(13, "HOLD", "#d8d8e0");
      s.center(19, "PS + CREATE", (t >> 3) % 2 ? "#5aa9ff" : "#2a4a77");
      s.center(26, "TO PAIR", "#666");
    },
    carousel(s, t) {
      s.text(1, 1, "HDK", "#d8d8e0"); s.text(50, 1, "1/3", "#555");
      s.hline(0, 7, 64, "#222");
      s.sprite(2, 11, "spark", (t >> 2) % 2 ? "#ff8a3d" : "#b3561d");
      s.text(13, 10, "RUNNING", "#ffb03d");
      s.text(13, 17, "BASH", "#5aa9ff");
      const tick = "PIO TEST -E NATIVE   ";
      const off = (t >> 1) % (tick.length * 4);
      s.text(1 - off, 25, tick + tick, "#888");
      s.px(28, 31, "#ff8a3d"); s.px(31, 31, "#444"); s.px(34, 31, "#444");
    },
    permission(s, t) {
      s.rect(0, 0, 64, 7, (t >> 3) % 2 ? "#3a0f33" : "#2a0a25");
      s.sprite(1, 1, "bang"); s.text(5, 1, "ALLOW BASH?", "#ff6fd8");
      s.text(1, 10, "RM -RF DIST", "#d8d8e0");
      s.text(1, 16, "&& PIO RUN", "#888");
      s.sprite(1, 25, "cross"); s.text(8, 25, "OK", "#5aa9ff");
      s.sprite(30, 25, "tri"); s.text(36, 25, "NO", "#3ddc84");
      s.sprite(54, 25, "square"); s.px(60, 27, "#555");
    },
    choice(s) {
      s.text(1, 1, "FRAMEWORK?", "#ffd23d");
      s.hline(0, 7, 64, "#222");
      s.rect(0, 9, 64, 7, "#1b2a44");
      s.text(1, 10, "> REACT", "#ffffff");
      s.text(1, 17, "  VUE", "#888");
      s.text(1, 24, "  SVELTE", "#888");
      s.sprite(58, 25, "cross");
    },
    done(s) {
      s.sprite(2, 2, "check"); s.text(11, 2, "DONE", "#3ddc84"); s.text(40, 2, "HDK", "#555");
      s.text(1, 11, "TESTS PASS", "#d8d8e0"); s.text(1, 17, "42/42", "#888");
      s.sprite(1, 25, "cross"); s.text(8, 25, "CONTINUE", "#5aa9ff");
    }
  };

  function mountScreens(root) {
    const list = (root || document).querySelectorAll("canvas[data-view]");
    list.forEach((cv) => {
      const name = cv.dataset.view, view = VIEWS[name];
      if (!view) { log("unknown view", name); return; }
      const s = Screen(cv, { scale: +cv.dataset.scale || 8 });
      let t = 0;
      const tick = () => { s.clear(); view(s, t++); s.draw(); };
      tick(); setInterval(tick, 80);
    });
    log("mounted", list.length, "screens");
  }

  // Sequence diagram: seq(el, ["Claude Code","Tidbyt","You"], [{f:0,t:1,l:"POST /hooks"},{note:"…",over:[1,2]},{f:1,t:0,l:"200",d:true}])
  function seq(el, actors, steps, opts) {
    opts = opts || {};
    const colW = opts.colW || 210, top = 46, rowH = 34, pad = 20;
    const W = pad * 2 + colW * (actors.length - 1) + 140;
    const H = top + rowH * (steps.length + 1);
    const x = (i) => pad + 70 + i * colW;
    const esc = (s) => String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;");
    let svg = `<svg viewBox="0 0 ${W} ${H}" class="seq" role="img" aria-label="sequence diagram">`;
    svg += `<defs><marker id="ah" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto"><path d="M0,0 L8,4 L0,8 z" fill="currentColor"/></marker></defs>`;
    actors.forEach((a, i) => {
      svg += `<rect x="${x(i) - 66}" y="6" width="132" height="26" rx="3" class="actor"/>`;
      svg += `<text x="${x(i)}" y="24" text-anchor="middle" class="actor-t">${esc(a)}</text>`;
      svg += `<line x1="${x(i)}" y1="32" x2="${x(i)}" y2="${H - 6}" class="life"/>`;
    });
    steps.forEach((s, k) => {
      const y = top + rowH * k + 14;
      if (s.note !== undefined) {
        const [a, b] = s.over || [s.at, s.at];
        let x1 = Math.min(x(a), x(b)) - 64, x2 = Math.max(x(a), x(b)) + 64;
        const need = String(s.note).length * 6.8 + 20, mid = (x1 + x2) / 2;
        if (x2 - x1 < need) { x1 = Math.max(2, mid - need / 2); x2 = Math.min(W - 2, mid + need / 2); }
        svg += `<rect x="${x1}" y="${y - 12}" width="${x2 - x1}" height="22" class="note${s.hot ? " hot" : ""}"/>`;
        svg += `<text x="${(x1 + x2) / 2}" y="${y + 3}" text-anchor="middle" class="note-t">${esc(s.note)}</text>`;
        return;
      }
      if (s.f === s.t) {
        svg += `<path d="M${x(s.f)},${y} h40 v12 h-40" class="msg${s.d ? " dash" : ""}" marker-end="url(#ah)"/>`;
        svg += `<text x="${x(s.f) + 46}" y="${y + 10}" class="msg-t">${esc(s.l)}</text>`;
        return;
      }
      svg += `<line x1="${x(s.f)}" y1="${y + 8}" x2="${x(s.t) + (s.t > s.f ? -4 : 4)}" y2="${y + 8}" class="msg${s.d ? " dash" : ""}${s.hot ? " hot" : ""}" marker-end="url(#ah)"/>`;
      svg += `<text x="${(x(s.f) + x(s.t)) / 2}" y="${y + 2}" text-anchor="middle" class="msg-t">${esc(s.l)}</text>`;
    });
    svg += "</svg>";
    el.innerHTML = svg;
  }

  window.Pixel = { Screen, VIEWS, mountScreens, seq, FONT, SPRITES };
  document.addEventListener("DOMContentLoaded", () => mountScreens());
})();
