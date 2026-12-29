"""Auto rotation in the web UI, the same on the SmallTV Pro and the SD PRO (after ui_patch.py and ui_i18n.py).

- a switch "Автоперемикання": the enabled apps take turns by themselves (/set?auto=1|0, app.json "auto")
- a "seconds on screen" field in each app card: /set?dur_<key>=<s> into app.json {"dur":{key:s}}
  (0 = stays on that app)

Each patch replaces one exact anchor; a missing anchor fails the build.
Keep the copies in firmware/tools and sdpro/tools identical.
"""

import re

DEFAULT_SEC = 15

PATCHES = [
    # per-app seconds: field in each app card
    ('<div class="app-name">${esc(item.label)}</div></div>`).join(\'\');',
     '<div class="app-name">${esc(item.label)}</div>'
     '<label class="app-sec"><input class="field" id="app-sec-${item.key}" type="number" min="0" max="3600" step="1" '
     'data-app-sec="${esc(item.key)}"><span>с</span></label></div>`).join(\'\');'),
    ('    .app-name{grid-area:name;',
     '    .app-row{grid-template-areas:"toggle open" "name name" "sec sec"}\n'
     '    .app-sec{grid-area:sec;display:flex;align-items:center;gap:6px;color:var(--muted);font-size:13px}\n'
     '    .app-sec .field{width:84px;padding:6px 8px}\n'
     '    .app-name{grid-area:name;'),
    ('<div class="hint">Вимкнені вкладки пропускаються при запуску й перемиканні.</div>',
     '<div class="hint">Вимкнені вкладки пропускаються при запуску й перемиканні.</div>'
     '<label class="line"><div><strong>Автоперемикання</strong><span>Вкладки змінюють одна одну самі: під кожним — '
     'скільки секунд його показувати (0 — лишатися на ньому).</span></div>'
     '<span class="switch"><input id="appAuto" type="checkbox"></span></label>'),
    # state: load "dur" with the app flags, show it, read it back, send it with the app settings
    ("        ensureValidBootTheme();\n        state.settings.ssid=String(config.a??'');",
     "        const appDur=app&&app.dur&&typeof app.dur==='object'?app.dur:{};\n"
     "        state.settings.dur=Object.fromEntries(APP_ITEMS.map(item=>[item.key,toInt(appDur[item.key],%d)]));\n"
     "        state.settings.auto=toInt(app&&app.auto,1)!==0;\n"
     "        ensureValidBootTheme();\n        state.settings.ssid=String(config.a??'');" % DEFAULT_SEC),
    ("    function syncAppControls(){\n      APP_ITEMS.forEach(item=>{",
     "    function syncAppControls(){\n"
     "      const auto=byId('appAuto');\n"
     "      if(auto) auto.checked=state.settings.auto!==false;\n"
     "      APP_ITEMS.forEach(item=>{\n"
     "        const sec=byId('app-sec-'+item.key);\n"
     "        if(sec&&document.activeElement!==sec) sec.value=String((state.settings.dur||{})[item.key]??%d);"
     % DEFAULT_SEC),
    ("        if(input) state.settings.apps[item.key]=input.getAttribute('aria-pressed')==='true';\n      });",
     "        if(input) state.settings.apps[item.key]=input.getAttribute('aria-pressed')==='true';\n"
     "        const sec=byId('app-sec-'+item.key);\n"
     "        if(sec){state.settings.dur=state.settings.dur||{};"
     "state.settings.dur[item.key]=Math.max(0,Math.min(3600,toInt(sec.value,%d)));}\n      });\n"
     "      if(byId('appAuto')) state.settings.auto=byId('appAuto').checked;" % DEFAULT_SEC),
    ("        APP_ITEMS.forEach(item=>query.push('app_'+item.key+'='+(state.settings.apps[item.key]?1:0)));",
     "        APP_ITEMS.forEach(item=>query.push('app_'+item.key+'='+(state.settings.apps[item.key]?1:0)));\n"
     "        APP_ITEMS.forEach(item=>query.push('dur_'+item.key+'='+((state.settings.dur||{})[item.key]??%d)));\n"
     "        query.push('auto='+(state.settings.auto===false?0:1));"
     % DEFAULT_SEC),
]

# Save when a seconds field or the switch changes.
LISTENER = """
    document.addEventListener('change',e=>{
      const sec=e.target.closest&&e.target.closest('[data-app-sec]');
      if(sec) persistAppSettings('Час показу збережено.');
      if(e.target.id==='appAuto') persistAppSettings(e.target.checked?'Автоперемикання ввімкнено.':'Автоперемикання вимкнено.');
    });
"""


def move_weather_save(html):
    """The stock page keeps the weather tab's «Зберегти» down in the GIF panel: put it under the city."""
    start = html.find('<div class="actions" style="margin-bottom:10px">\n          <p>Збереження міста')
    if start < 0 or html.count('id="saveWeather"') != 1:
        raise RuntimeError("ui_rotation: weather save block not found")
    end = start
    for _ in range(2):  # the button row, then the block itself
        end = html.index("</div>", end) + len("</div>")
    block, html = html[start:end], html[:start] + html[end:]
    hint = html.find('<div class="hint">У хвилинах.', html.find('id="weatherInterval"'))
    if hint < 0:
        raise RuntimeError("ui_rotation: weather interval hint not found")
    at = html.index("</div>", hint) + len("</div>")
    return html[:at] + "\n            " + block + html[at:]


def drop_extra_captions(html):
    """Lines that only repeat the tab name: the note under the tabs, the caption over each page title."""
    html, notes = re.subn(r'\s*<div class="subnav-note">[^<]*</div>', "", html)
    html, caps = re.subn(r'(<div class="panel hero[^"]*">\s*<div>)\s*<div class="eyebrow">[^<]*</div>', r"\1", html)
    if not notes or not caps:
        raise RuntimeError("ui_rotation: extra captions not found")
    return html


# Checkboxes and the ON/OFF buttons of the tab list look like iPhone switches.
IOS_SWITCHES = """
    input[type=checkbox],.switch input,button.app-switch{
      -webkit-appearance:none;appearance:none;position:relative;flex:none;box-sizing:border-box;
      width:51px;height:31px;min-width:51px;min-height:31px;margin:0;padding:0;border:0;border-radius:16px;
      background:#39393d;box-shadow:none;cursor:pointer;transition:background .25s ease}
    input[type=checkbox]::after,button.app-switch::after{
      content:'';position:absolute;top:2px;left:2px;width:27px;height:27px;border-radius:50%;background:#fff;
      box-shadow:0 3px 8px rgba(0,0,0,.25),0 1px 1px rgba(0,0,0,.2);transition:transform .25s ease}
    input[type=checkbox]:checked,button.app-switch.on{background:#34c759}
    input[type=checkbox]:checked::after,button.app-switch.on::after{transform:translateX(20px)}
    button.app-switch{font-size:0;color:transparent}
    button.app-switch.off{background:#39393d}
"""


def apply(html):
    html = drop_extra_captions(move_weather_save(html))
    if html.count("</style>") != 1:
        raise RuntimeError("ui_rotation: </style> not found once")
    html = html.replace("</style>", IOS_SWITCHES + "  </style>")
    for old, new in PATCHES:
        if html.count(old) != 1:
            raise RuntimeError("ui_rotation: anchor not found once: " + old[:70])
        html = html.replace(old, new)
    i = html.rfind("</script>")
    if i < 0:
        raise RuntimeError("ui_rotation: no </script>")
    return html[:i] + LISTENER + html[i:]
