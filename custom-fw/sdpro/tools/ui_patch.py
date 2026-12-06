"""UA Smart Box additions to the stock web UI (web/stock_index.html).

Each patch replaces one exact anchor in the stock page; a missing anchor fails the build
instead of silently shipping a broken UI.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(__file__))
from gen_ukraine_map import LABELS as CITIES  # noqa: E402  screen labels: oblast centres

REGIONS_UK = [
    "АР Крим", "Волинська область", "Вінницька область", "Дніпропетровська область",
    "Донецька область", "Житомирська область", "Закарпатська область", "Запорізька область",
    "Івано-Франківська область", "м. Київ", "Київська область", "Кіровоградська область",
    "Луганська область", "Львівська область", "Миколаївська область", "Одеська область",
    "Полтавська область", "Рівненська область", "Севастополь", "Сумська область",
    "Тернопільська область", "Харківська область", "Херсонська область", "Хмельницька область",
    "Черкаська область", "Чернівецька область", "Чернігівська область",
]

_home_options = '<option value="-1">— немає —</option>' + "".join(
    '<option value="%d">%s</option>' % (i, n if n.endswith(CITIES[i]) else "%s — %s" % (n, CITIES[i]))
    for i, n in sorted(enumerate(REGIONS_UK), key=lambda x: x[1])
)

ALERTS_VIEW = """
    <section class="view hidden" id="view-alerts">
      <div class="panel hero">
        <div>
          <div class="eyebrow">Повітряні тривоги</div>
          <h1>Мапа тривог України</h1>
          <p class="lead">Області на мапі: червона — тривога в усій області (або в усіх її районах), помаранчева — в частині районів, сіра — джерело не дало даних.</p>
        </div>
        <div class="hero-side">
          <div class="chip-row">
            <div class="chip"><span>Джерело</span><b id="alertsSrcLabel">-</b></div>
            <div class="chip"><span>Оновлення</span><b id="alertsIntervalLabel">30 с</b></div>
          </div>
          <div class="chip-row">
            <button class="btn hero-open" type="button" data-open-app="Alerts" data-app-key="alerts" data-app-label="Повітряні тривоги">Відкрити на пристрої</button>
          </div>
        </div>
      </div>

      <div class="grid2">
        <div class="panel">
          <div class="section-head">
            <div>
              <div class="eyebrow">Дані</div>
              <h2>Джерело</h2>
            </div>
          </div>
          <div class="stack">
            <label class="pair"><span>Джерело</span><select class="select" id="alertsSrc">
              <option value="klymenko">vadimklimenko.com (без токена, області й райони)</option>
              <option value="neptun">neptun.in.ua (без токена, області й райони)</option>
              <option value="ubilling">ubilling.net.ua (без токена, лише області, без Криму; найменш точне)</option>
              <option value="alertsinua">alerts.in.ua (потрібен токен)</option>
            </select></label>
            <label class="pair"><span>Токен alerts.in.ua</span><input class="field" id="alertsToken" placeholder="лише для alerts.in.ua" autocomplete="off"></label>
            <label class="pair"><span>Інтервал оновлення (с, мінімум 15)</span><input class="field" id="alertsInterval" inputmode="numeric" placeholder="30"></label>
            <div class="hint">Токен: напишіть на <b>api@alerts.in.ua</b>. Ліміт — близько 10 запитів на хвилину.</div>
            <div class="hint">Дані: <a href="https://neptun.in.ua/" target="_blank" rel="noopener noreferrer">Карта повітряних тривог — NEPTUN</a>, vadimklimenko.com, ubilling.net.ua, alerts.in.ua.
              Це агрегатори, а не офіційна система оповіщення: завжди орієнтуйтеся на офіційні сигнали тривоги.</div>
          </div>
        </div>

        <div class="panel">
          <div class="section-head">
            <div>
              <div class="eyebrow">Екран</div>
              <h2>Мій регіон</h2>
            </div>
          </div>
          <div class="stack">
            <label class="pair"><span>Виділяти й показувати статус для</span><select class="select" id="alertsHome">%s</select></label>
            <label class="pair"><span>Колір годинника під мапою</span><input class="field" type="color" id="alertsClockColor" value="#ffffff"></label>
            <div class="hint">Регіон обведено білим на мапі.</div>
            <div class="hint">Під мапою замість назви області показано її обласний центр (для Київської — «Київщина»):
              екран малий, і лише коротка назва вміщується в один рядок із годинником. Колір назви — статус регіону:
              зелений — тривоги немає, помаранчевий — тривога в частині районів, червоний — в усій області.
              Розмір шрифту підібрано для кожного міста окремо — найбільший, за якого місто й годинник уміщуються в рядок.</div>
            <div class="hint">Коли в регіоні починається тривога, пристрій відкриває мапу й 10 секунд блимає кольором тривоги.</div>
            <label class="pair"><span>Автоперемикання на мапу</span><select class="select" id="alertsAuto"><option value="0">Вимкнено</option><option value="1">Зміни по всій Україні</option><option value="2">Лише зміни в моєму регіоні</option></select></label>
            <div class="hint">Коли змінюються тривоги (будь-де або лише в моєму регіоні), пристрій на 5 секунд показує мапу, потім повертається до попереднього екрана.</div>
          </div>
        </div>
      </div>

      <div class="panel actions">
        <p>Збереження налаштувань мапи тривог.</p>
        <div class="chip-row">
          <button class="ghost" id="testAlertRed" type="button">Перевірити сигнал</button>
          <button class="ghost" id="testAlertOrange" type="button">Перевірити часткову</button>
          <button class="ghost" id="reloadAlerts" type="button">Оновити</button>
          <button class="btn" id="saveAlerts" type="button">Зберегти</button>
        </div>
      </div>
    </section>
""" % _home_options

OUTAGE_REGIONS = [
    ("poe", "Полтавська — офіційний сайт Полтаваобленерго"),
    ("y:Poltavaoblenergo", "Полтавська — копія (yaroslav2901)"), ("y:Cherkasyoblenergo", "Черкаська"),
    ("y:Chernihivoblenergo", "Чернігівська"), ("y:Kharkivoblenerho", "Харківська"),
    ("y:Khmelnytskoblenerho", "Хмельницька"), ("y:Lvivoblenerho", "Львівська"),
    ("y:Prykarpattiaoblenerho", "Івано-Франківська"), ("y:Rivneoblenergo", "Рівненська"),
    ("y:Ternopiloblenerho", "Тернопільська"), ("y:Zakarpattiaoblenerho", "Закарпатська"),
    ("y:Zaporizhzhiaoblenergo", "Запорізька"), ("y:Zhytomyroblenergo", "Житомирська"),
    ("b:kyiv", "м. Київ (ДТЕК)"), ("b:kyiv-region", "Київська (ДТЕК)"),
    ("b:dnipro", "Дніпропетровська (ДТЕК)"), ("b:odesa", "Одеська (ДТЕК)"),
]
_outage_regions = "".join('<option value="%s">%s</option>' % r for r in OUTAGE_REGIONS)
_outage_groups = "".join('<option value="%d.%d">%d.%d</option>' % (q, s, q, s) for q in range(1, 7) for s in (1, 2))

OUTAGE_VIEW = """
    <section class="view hidden" id="view-outage">
      <div class="panel hero">
        <div>
          <div class="eyebrow">Світло</div>
          <h1>Графік відключень</h1>
          <p class="lead">Графік погодинних відключень (ГПВ) для вашої черги: циферблат на 24 години — внутрішнє кільце 0–12, зовнішнє 12–24. Зелений — світло є, рожевий — відключення, жовтий — можливе. Довге натискання кнопки на пристрої — завтра.</p>
        </div>
        <div class="hero-side">
          <div class="chip-row">
            <div class="chip"><span>Черга</span><b id="outageGroupLabel">-</b></div>
            <div class="chip"><span>Оновлення</span><b id="outageIntervalLabel">10 хв</b></div>
          </div>
          <div class="chip-row">
            <button class="btn hero-open" type="button" data-open-app="Outage" data-app-key="outage" data-app-label="Світло">Відкрити на пристрої</button>
          </div>
        </div>
      </div>

      <div class="panel">
        <div class="section-head">
          <div>
            <div class="eyebrow">Дані</div>
            <h2>Область і черга</h2>
          </div>
        </div>
        <div class="stack">
          <label class="pair"><span>Область (обленерго)</span><select class="select" id="outageSrc">%s</select></label>
          <label class="pair"><span>Черга (підчерга)</span><select class="select" id="outageGroup">%s</select></label>
          <label class="pair"><span>Інтервал оновлення (хв, мінімум 5)</span><input class="field" id="outageInterval" inputmode="numeric" placeholder="10"></label>
          <label class="line"><div><strong>Показувати чергу</strong><span>Номер черги в центрі равлика. Без нього години без світла й зі світлом — більшими цифрами.</span></div><span class="switch"><input id="outageShowQueue" type="checkbox"></span></label>
          <label class="pair"><span>Колір стрілки «зараз» на равлику</span><input class="field" type="color" id="outageHandColor" value="#ff0000"></label>
          <div class="hint">Полтава: офіційний графік з <a href="https://www.poe.pl.ua/disconnection/power-outages/" target="_blank" rel="noopener noreferrer">poe.pl.ua</a>.
            Інші області: відкриті копії сайтів обленерго —
            <a href="https://github.com/yaroslav2901/OE_OUTAGE_DATA" target="_blank" rel="noopener noreferrer">yaroslav2901/OE_OUTAGE_DATA</a>
            та <a href="https://github.com/Baskerville42/outage-data-ua" target="_blank" rel="noopener noreferrer">Baskerville42/outage-data-ua</a> (ДТЕК).
            Можуть відставати від офіційного сайту і не містять аварійних відключень.</div>
        </div>
      </div>

      <div class="panel actions">
        <p>Збереження налаштувань графіка відключень.</p>
        <div class="chip-row">
          <button class="ghost" id="reloadOutage" type="button">Оновити</button>
          <button class="btn" id="saveOutage" type="button">Зберегти</button>
        </div>
      </div>
    </section>
""" % (_outage_regions, _outage_groups)

OUTAGE_JS = """
    // ---- UA Smart Box: power outage schedule ----
    state.outage={src:'poe',grp:'1.1',interval:10,hc:'#ff0000',sq:true};
    function syncOutageForm(){
      byId('outageSrc').value=state.outage.src;
      byId('outageGroup').value=state.outage.grp;
      byId('outageInterval').value=state.outage.interval;
      byId('outageHandColor').value=state.outage.hc;
      byId('outageShowQueue').checked=state.outage.sq;
      byId('outageGroupLabel').textContent=state.outage.grp;
      byId('outageIntervalLabel').textContent=state.outage.interval+' хв';
    }
    function loadOutageConfig(force){
      return once('outage',force,async()=>{
        const o=await getJson('/.sys/outage.json');
        state.outage.src=String(o.src??'poe');
        state.outage.grp=String(o.grp??'1.1');
        state.outage.interval=Math.max(5,toInt(o.i,10));
        state.outage.hc=/^#[0-9a-fA-F]{6}$/.test(String(o.hc??''))?String(o.hc).toLowerCase():'#ff0000';
        state.outage.sq=toInt(o.sq,1)!==0;
        syncOutageForm();
      });
    }
    async function saveOutage(){
      state.outage.src=byId('outageSrc').value;
      state.outage.grp=byId('outageGroup').value;
      state.outage.interval=Math.max(5,toInt(byId('outageInterval').value,10));
      state.outage.hc=byId('outageHandColor').value;
      state.outage.sq=byId('outageShowQueue').checked;
      setBusy(true);
      try{
        await send('/set?out_src='+encodeURIComponent(state.outage.src)+'&out_grp='+encodeURIComponent(state.outage.grp)+'&out_i='+state.outage.interval+'&out_hc='+encodeURIComponent(state.outage.hc)+'&out_sq='+(state.outage.sq?1:0));
        syncOutageForm();
        toast('Налаштування відключень збережено.',1);
      }catch(err){toast('Не вдалося зберегти: '+err.message,0)}
      setBusy(false);
    }
    setTimeout(()=>{
      byId('saveOutage').addEventListener('click',saveOutage);
      byId('reloadOutage').addEventListener('click',()=>reloadView('outage',false,true));
    },0);
"""

ALERTS_JS = """
    // ---- UA Smart Box: air alerts ----
    state.alerts={src:'klymenko',token:'',interval:30,home:'-1',cc:'#ffffff'};
    const ALERT_SRC_LABELS={klymenko:'Klymenko',neptun:'NEPTUN',ubilling:'ubilling',alertsinua:'alerts.in.ua'};
    function syncAlertsForm(){
      byId('alertsSrc').value=state.alerts.src;
      byId('alertsToken').value=state.alerts.token;
      byId('alertsInterval').value=state.alerts.interval;
      byId('alertsHome').value=state.alerts.home;
      byId('alertsClockColor').value=state.alerts.cc;
      byId('alertsAuto').value=state.alerts.auto||'0';
      byId('alertsSrcLabel').textContent=ALERT_SRC_LABELS[state.alerts.src]||state.alerts.src;
      byId('alertsIntervalLabel').textContent=state.alerts.interval+' с';
    }
    function loadAlertsConfig(force){
      return once('alerts',force,async()=>{
        const a=await getJson('/.sys/alerts.json');
        state.alerts.src=String(a.src??'klymenko');
        state.alerts.token=String(a.token??'');
        state.alerts.interval=Math.max(15,toInt(a.i,30));
        state.alerts.home=String(a.home??'-1');
        state.alerts.cc=/^#[0-9a-f]{6}$/i.test(String(a.cc??''))?String(a.cc).toLowerCase():'#ffffff';
        state.alerts.auto=String(a.auto??'0');
        syncAlertsForm();
      });
    }
    async function saveAlerts(){
      state.alerts.src=byId('alertsSrc').value;
      state.alerts.token=byId('alertsToken').value.trim();
      state.alerts.interval=Math.max(15,toInt(byId('alertsInterval').value,30));
      state.alerts.home=byId('alertsHome').value;
      state.alerts.cc=byId('alertsClockColor').value;
      state.alerts.auto=byId('alertsAuto').value;
      if(state.alerts.src==='alertsinua'&&!state.alerts.token){toast('Для alerts.in.ua потрібен токен.',0);return}
      setBusy(true);
      try{
        await send('/set?al_src='+encodeURIComponent(state.alerts.src)+'&al_token='+encodeURIComponent(state.alerts.token)+'&al_i='+state.alerts.interval+'&al_home='+encodeURIComponent(state.alerts.home)+'&al_cc='+encodeURIComponent(state.alerts.cc)+'&al_auto='+encodeURIComponent(state.alerts.auto||'0'));
        syncAlertsForm();
        toast('Налаштування тривог збережено.',1);
      }catch(err){toast('Не вдалося зберегти тривоги: '+err.message,0)}
      setBusy(false);
    }
    setTimeout(()=>{
      byId('saveAlerts').addEventListener('click',saveAlerts);
      byId('reloadAlerts').addEventListener('click',()=>reloadView('alerts',false,true));
      byId('testAlertRed').addEventListener('click',()=>send('/alerts/test?level=2').then(()=>toast('Сигнал надіслано.',1)).catch(e=>toast(e.message,0)));
      byId('testAlertOrange').addEventListener('click',()=>send('/alerts/test?level=1').then(()=>toast('Сигнал надіслано.',1)).catch(e=>toast(e.message,0)));
    },0);
"""

PATCHES = [
    # tab button
    (r'(<button class="tab" data-view="monitor">Monitor</button>)',
     r'\1\n        <button class="tab" data-view="alerts">Тривоги</button>\n        <button class="tab" data-view="outage">Світло</button>'),
    # view section, before the settings view
    (r'(\n\s*<section class="view hidden" id="view-settings">)', (ALERTS_VIEW + OUTAGE_VIEW).replace('\\', r'\\') + r'\1'),
    # app list: toggle, boot app, open button
    (r"(\{key:'settings',label:'Settings',name:'Settings',index:'8'\})(\s*\])",
     r"\1,\n      {key:'alerts',label:'Повітряні тривоги',name:'Alerts',index:'9'},\n      {key:'outage',label:'Світло',name:'Outage',index:'10'}\2"),
    (r"const APP_VIEWS=\['btc','cg','stock','weather','time','image','monitor'\];",
     "const APP_VIEWS=['btc','cg','stock','weather','time','image','monitor','alerts','outage'];"),
    (r"(const VIEW_LABELS=\{[^}]*monitor:'Monitor',)", r"\1alerts:'Alerts',outage:'Світло',"),
    (r"(\n(\s*)if\(view==='monitor'\) return loadMonitorConfig\(force\);)",
     r"\1\n\2if(view==='alerts') return loadAlertsConfig(force);\n\2if(view==='outage') return loadOutageConfig(force);"),
    # JS helpers, before loadView
    (r"(\n\s*function loadView\(view,force\)\{)", (ALERTS_JS + OUTAGE_JS).replace('\\', r'\\') + r"\1"),
    # clock: seconds or the power countdown under the time
    (r'(\n(\s*)<label class="pair"><span>Date Format</span>)',
     r'\n\2<label class="pair"><span>Під часом</span><select class="select" id="timeSecMode">'
     r'<option value="0">Секунди</option><option value="1">Відлік до вимкнення / ввімкнення світла</option></select></label>'
     r'\n\2<div class="hint">Відлік береться з графіка вкладки «Світло» (застосунок «Світло» має бути увімкнений). '
     r'Рожевий — до вимкнення, зелений — до ввімкнення. Без графіка показуються секунди.</div>\1'),
    (r"(\n(\s*)state\.time\.tzOffset=String\(tz\.offset\?\?'0'\);)",
     r"\1\n\2state.time.sm=String((await getJson('/.sys/clock.json')).sm??'0');"),
    (r"(\n(\s*)byId\('timeNtp'\)\.value=state\.time\.ntp;)", r"\1\n\2byId('timeSecMode').value=state.time.sm||'0';"),
    (r"(\n(\s*)state\.time\.ntp=byId\('timeNtp'\)\.value\.trim\(\);)", r"\1\n\2state.time.sm=byId('timeSecMode').value;"),
    (r"(\n(\s*)await send\('/set\?ntp='\+encodeURIComponent\(state\.time\.ntp\)\);)",
     r"\1\n\2await send('/set?sec_mode='+encodeURIComponent(state.time.sm||'0'));"),
    # Wi-Fi: the remembered networks (the device connects to the strongest one in range)
    (r'(<p class="wifi-note">[^<]*</p>)',
     r'\1\n          <div class="hint">Пристрій пам’ятає 5 останніх мереж і сам підключається до найсильнішої з них — '
     r'зручно, якщо переносите його. Без мережі він відкриває точку доступу UASmartBox-XXXX (XXXX — останні 4 символи MAC) і щохвилини шукає знайомі мережі.</div>'
     r'\n          <div class="stack" id="wifiKnown"></div>'),
    (r"(\n(\s*)async function loadWifiList\(silent,force\)\{)",
     r"\n\2async function loadWifiKnown(){"
     r"\n\2  const box=byId('wifiKnown');if(!box) return;"
     r"\n\2  const d=await getJson('/wifiknown.json');const list=Array.isArray(d.list)?d.list:[];"
     r"\n\2  box.innerHTML=list.length?list.map(s=>`<div class=\"line\"><div><strong>${esc(s)}</strong><span>${s===d.current?'підключено':'збережена'}</span></div>"
     r"<button class=\"ghost\" type=\"button\" data-forget=\"${esc(s)}\">Забути</button></div>`).join(''):'<div class=\"hint\">Збережених мереж немає.</div>';"
     r"\n\2  box.querySelectorAll('[data-forget]').forEach(b=>b.addEventListener('click',()=>{"
     r"\n\2    const s=b.dataset.forget;"
     r"\n\2    if((s===d.current||list.length===1)&&!confirm(list.length===1?'Це остання збережена мережа. Після перезапуску пристрій відкриє точку доступу UASmartBox-XXXX. Забути?':'Пристрій зараз підключений до цієї мережі й лишиться в ній до перезапуску. Забути?')) return;"
     r"\n\2    send('/wififorget?s='+encodeURIComponent(s)).then(()=>{toast('Мережу забуто.',1);loadWifiKnown();}).catch(e=>toast(e.message,0));"
     r"\n\2  }));"
     r"\n\2}\1"),
    (r"(\n(\s*)const select=byId\('wifiSelect'\);\n\s*if\(force\) loaded\.wifi=0;)",
     r"\n\2loadWifiKnown();\1"),
    # ...and show them as soon as the System tab loads, not only after a scan
    (r"(function loadSettingsConfig\(force\)\{\n(\s*)return once\('settings',force,async\(\)=>\{)",
     r"\1\n\2  loadWifiKnown().catch(()=>{});"),
    # the vendor's GitHub links -> the device's own address
    (r'<a href="https://github\.com/GeekMagicClock/smalltv-pro/tree/main/user%20manual"[^>]*>[^<]*</a>',
     r'<a href="http://uasmartbox.local" target="_blank" rel="noopener">uasmartbox.local</a>'),
    (r'<a href="https://github\.com/GeekMagicClock/smalltv-pro"[^>]*>[^<]*</a>',
     r'<a href="http://uasmartbox.local" target="_blank" rel="noopener">uasmartbox.local</a>'),
    # softer default "up" green (pure #00ff00 is glaring on the panel)
    (r"shared:\{up_fg:'#000000',up_bg:'#00ff00',(.*?)pct_up_bg:'#00ff00'",
     r"shared:{up_fg:'#000000',up_bg:'#2ebd6b',\1pct_up_bg:'#2ebd6b'"),
    (r"state\.shared\.up_bg=String\(colors\.up_bg\?\?'#00ff00'\)", "state.shared.up_bg=String(colors.up_bg??'#2ebd6b')"),
    (r"state\.shared\.pct_up_bg=String\(colors\.pct_up_bg\?\?'#00ff00'\)", "state.shared.pct_up_bg=String(colors.pct_up_bg??'#2ebd6b')"),
    # "Save Bitcoin" also saves the shared palette and separators shown on the same tab (stock saved
    # them only with "Save Market Style", so a changed thousands separator was silently lost)
    (r"(\n(\s*)p\.set\('rot_i',state\.btc\.rot\);)",
     r"\1\n\2readSharedForm();\n\2Object.entries(state.shared).forEach(([k,v])=>p.set(k,v));"),
    # firmware name in the tab title and the page header
    (r"<title>GeekMagic PRO</title>", "<title>UA Smart Box</title>"),
]


# App order everywhere (tabs, app list, boot-app list), as on the device (APP_ORDER in src/apps.h).
APP_ORDER = ["weather", "clock", "alerts", "outage", "bitcoin", "stock", "coingecko", "picture", "monitor", "idea", "settings"]
VIEW_ORDER = ["weather", "time", "alerts", "outage", "btc", "stock", "cg", "image", "monitor"]


def reorder(html):
    # web tabs
    m = re.search(r'(<div class="app-tabs">\n)((?:\s*<button class="tab[^"]*" data-view="[a-z]+">[^<]*</button>\n)+)', html)
    if not m:
        raise RuntimeError("ui_patch: app tabs not found")
    buttons = re.findall(r'\s*<button class="tab[^"]*" data-view="([a-z]+)">([^<]*)</button>\n', m.group(2))
    label = dict(buttons)
    if sorted(label) != sorted(VIEW_ORDER):
        raise RuntimeError("ui_patch: unexpected app tabs " + ",".join(label))
    tabs = "".join('        <button class="tab%s" data-view="%s">%s</button>\n' % (" active" if i == 0 else "", v, label[v])
                   for i, v in enumerate(VIEW_ORDER))
    html = html[:m.start(2)] + tabs + html[m.end(2):]
    # first view by default (was Bitcoin)
    for old, new in [("view:'btc',", "view:'weather',"), ("return 'btc';", "return 'weather';"),
                     ("restored:'btc';", "restored:'weather';"), ("if(!isValidView(view)) view='btc';", "if(!isValidView(view)) view='weather';"),
                     ("restoredView:'btc');", "restoredView:'weather');")]:
        if html.count(old) != 1:
            raise RuntimeError("ui_patch: default view anchor: " + old)
        html = html.replace(old, new)
    html = html.replace('<section class="view" id="view-btc">', '<section class="view hidden" id="view-btc">', 1)
    html = html.replace('<section class="view hidden" id="view-weather">', '<section class="view" id="view-weather">', 1)
    # app list and boot-app options: sorted, numbered by position
    anchor = "const APP_OPTS=[['-1','None']].concat(APP_ITEMS.map(item=>[item.index,`${Number(item.index)+1}. ${item.label}`]));"
    if html.count(anchor) != 1:
        raise RuntimeError("ui_patch: APP_OPTS anchor")
    html = html.replace(anchor, "const APP_ORDER=%s;\n    APP_ITEMS.sort((a,b)=>APP_ORDER.indexOf(a.key)-APP_ORDER.indexOf(b.key));\n"
                        "    const APP_OPTS=[['-1','None']].concat(APP_ITEMS.map((item,i)=>[item.index,`${i+1}. ${item.label}`]));"
                        % ("[" + ",".join("'%s'" % k for k in APP_ORDER) + "]"))
    return html


def apply(html):
    for pattern, repl in PATCHES:
        html, n = re.subn(pattern, repl, html, count=1)
        if n != 1:
            raise RuntimeError("ui_patch: anchor not found: " + pattern[:60])
    return reorder(html)
