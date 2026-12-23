'use strict';
(() => {
  const $ = (selector) => document.querySelector(selector);
  const escapeHTML = (value) => String(value).replace(/[&<>"']/g, (character) => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[character]));
  const APP_LIST = [
    ['phone','📞','Phone'],['messages','💬','Messages'],['browser','🌐','Browser'],['music','🎵','Music'],
    ['photos','🌄','Photos'],['camera','📷','Camera'],['settings','⚙️','Settings'],['files','📁','Files'],
    ['notes','📝','Notes'],['calendar','📅','Calendar'],['clock','⏱️','Clock'],['store','🛍️','App Catalog'],
    ['calculator','🧮','Calculator'],['weather','☀️','Weather'],['contacts','👤','Contacts'],['about','◈','About']
  ];
  const DEFAULT_FILES = {
    'readme.txt':'Welcome to SE OpenOS Alpha 3.5.\nThis is a virtual file held in memory for this session.',
    'project-plan.txt':'SE OpenOS project plan\n1. Mobile interface\n2. AArch64 kernel scaffold\n3. Bootloader research\n4. QEMU testing\n5. iPhone SE 2020 hardware research'
  };
  // All user-entered demo content is memory-only and disappears when the app closes or reloads.
  // The service worker may cache the app's own static files for offline launch, never user content.
  const volatileStore = new Map();
  const storage = {
    read(key, fallback) { return volatileStore.has(key) ? volatileStore.get(key) : fallback; },
    write(key, value) { volatileStore.set(key, value); return true; },
    clear() { volatileStore.clear(); }
  };
  const state = {
    view:'lock', app:null, overlay:null,
    wallpaper:storage.read('wallpaper',0), username:storage.read('username','OpenOS user'),
    brightness:storage.read('brightness',80), volume:storage.read('volume',60),
    toggles:{wifi:true,bluetooth:false,airplane:false,flashlight:false,focus:false},
    notes:storage.read('notes','Welcome to SE OpenOS!\n\nThis is your personal notes app.\n\nTarget device: iPhone SE (2nd generation), 2020.'),
    files:storage.read('files',DEFAULT_FILES),
    messages:[{text:'Hey! Welcome to your new phone OS 👋',out:false},{text:'Thanks! Checking out OpenOS.',out:true}],
    notifications:[{title:'Welcome to SE OpenOS',text:'Mobile Edition Alpha 3.5 is ready to explore.',time:'Now'},{title:'Device profile',text:'Configured for iPhone SE (2nd generation), 2020.',time:'Just now'}],
    dial:'',photos:0,musicPlaying:false,calc:{display:'0',first:null,operator:null,reset:false},
    stopwatchElapsed:0,stopwatchStarted:0,editingFile:null
  };
  const appById = (id) => APP_LIST.find((app) => app[0] === id);
  const showToast = (message) => {
    const toast = $('#toast'); toast.textContent = message; toast.classList.remove('hidden');
    clearTimeout(showToast.timer); showToast.timer = setTimeout(() => toast.classList.add('hidden'), 2300);
  };
  const notify = (title, text) => { state.notifications.unshift({title,text,time:'Now'}); state.notifications = state.notifications.slice(0,8); };
  const save = (key, value) => { if (!storage.write(key,value)) showToast('Storage is unavailable or full.'); };
  function updateClock() {
    const now = new Date();
    const time = now.toLocaleTimeString([], {hour:'numeric',minute:'2-digit'});
    const statusTime = $('#status-time'); if (statusTime) statusTime.textContent = time; $('#lock-clock').textContent = time; $('#widget-clock').textContent = time;
    const date = now.toLocaleDateString([], {weekday:'long',month:'long',day:'numeric'});
    $('#lock-date').textContent = date; $('#widget-date').textContent = date.toUpperCase();
    const clock = $('#clock-big'); if (clock) clock.textContent = now.toLocaleTimeString([], {hour:'2-digit',minute:'2-digit',second:'2-digit'});
    const stopwatch = $('#stopwatch-value');
    if (stopwatch) { const ms = state.stopwatchElapsed + (state.stopwatchStarted ? Date.now() - state.stopwatchStarted : 0); stopwatch.textContent = `${String(Math.floor(ms/60000)).padStart(2,'0')}:${String(Math.floor(ms/1000)%60).padStart(2,'0')}.${Math.floor(ms/100)%10}`; }
  }
  function applyWallpaper() {
    const screen = $('#screen'); screen.classList.remove('wallpaper-violet','wallpaper-green');
    if (state.wallpaper === 1) screen.classList.add('wallpaper-violet');
    if (state.wallpaper === 2) screen.classList.add('wallpaper-green');
  }
  function renderHome() {
    const makeButton = (app) => `<button class="app-button" data-action="open-app" data-app="${app[0]}" aria-label="Open ${app[2]}"><span class="app-icon">${app[1]}</span><span>${app[2]}</span></button>`;
    $('#app-grid').innerHTML = APP_LIST.filter((app) => !['phone','messages','browser','music'].includes(app[0])).map(makeButton).join('');
    $('#dock').innerHTML = APP_LIST.filter((app) => ['phone','messages','browser','music'].includes(app[0])).map(makeButton).join('');
  }
  function hideOverlays() { ['control-center','notification-center','search-overlay'].forEach((id) => $('#'+id).classList.add('hidden')); state.overlay = null; }
  function showHome() {
    state.view='home'; state.app=null; hideOverlays(); $('#lock-screen').classList.add('hidden'); $('#app-screen').classList.add('hidden'); $('#home-screen').classList.remove('hidden'); $('#app-state').textContent='UNLOCKED';
  }
  function showLock() {
    state.view='lock'; state.app=null; hideOverlays(); $('#home-screen').classList.add('hidden'); $('#app-screen').classList.add('hidden'); $('#lock-screen').classList.remove('hidden'); $('#app-state').textContent='LOCKED';
  }
  function showOverlay(id) {
    if (state.view==='lock' && id==='control-center') showHome();
    hideOverlays(); state.overlay=id; $('#'+id).classList.remove('hidden');
    if (id==='control-center') renderControls();
    if (id==='notification-center') renderNotifications();
    if (id==='search-overlay') $('#app-search').focus();
  }
  function renderControls() {
    const options={wifi:['◉','Wi-Fi'],bluetooth:['ᛒ','Bluetooth'],airplane:['✈','Airplane mode'],flashlight:['▣','Flashlight'],focus:['☾','Focus']};
    $('#control-grid').innerHTML=Object.entries(options).map(([key,value])=>`<button class="control ${state.toggles[key]?'active':''}" data-action="toggle" data-key="${key}"><span>${value[0]}</span>${value[1]} · ${state.toggles[key]?'On':'Off'}</button>`).join('');
    $('#brightness-slider').value=state.brightness; $('#volume-slider').value=state.volume; $('#brightness-value').textContent=state.brightness+'%'; $('#volume-value').textContent=state.volume+'%';
  }
  function renderNotifications() {
    $('#notification-list').innerHTML=state.notifications.length ? state.notifications.map((note)=>`<div class="notification"><div class="row"><b>${escapeHTML(note.title)}</b><span class="muted">${escapeHTML(note.time)}</span></div><div style="margin-top:5px;color:#d5e5f2">${escapeHTML(note.text)}</div></div>`).join('') : '<div class="notification">You are all caught up.</div>';
  }
  function commonHeader() { return '<div class="muted small" style="margin-bottom:10px">SE OPENOS · MOBILE EDITION</div>'; }
  function openApp(id) {
    const app=appById(id); if (!app) return;
    if (state.view==='lock') showHome(); hideOverlays(); state.view='app'; state.app=id;
    $('#home-screen').classList.add('hidden'); $('#app-screen').classList.remove('hidden'); $('#app-title').textContent=app[2]; $('#app-state').textContent=id.toUpperCase()+' OPEN';
    renderApp(id);
  }
  function card(content) { return `<div class="app-card">${content}</div>`; }
  function renderApp(id) {
    const body=$('#app-content'); let html='';
    switch(id) {
      case 'phone':
        html=commonHeader()+`<div style="text-align:center;font-size:27px;font-weight:650;margin:8px 0 5px">${escapeHTML(state.dial||'Enter number')}</div><div class="muted" style="text-align:center">Dial pad</div><div class="keypad">${['1','2','3','4','5','6','7','8','9','*','0','#'].map((key)=>`<button data-action="digit" data-value="${key}">${key}</button>`).join('')}</div><div style="display:flex;justify-content:center;gap:12px"><button class="primary-button" style="background:#20a66a;border-radius:30px;width:62px;height:48px;font-size:18px" data-action="call">☎</button><button class="secondary-button" data-action="erase-digit">⌫</button></div>${card('<b>Favorites</b><div class="row" style="margin-top:10px"><span>★ Alex · Demo contact</span><button class="secondary-button" data-action="demo-call">Call</button></div>')}<p class="muted small">Calls are simulated. No telephone network is connected.</p>`; break;
      case 'messages':
        html=commonHeader()+card(`<b>Messages · Demo chat</b><div style="min-height:190px;padding:8px 0" id="chat-messages">${state.messages.map((message)=>`<div class="bubble ${message.out?'out':''}">${escapeHTML(message.text)}</div>`).join('')}</div><form id="message-form" style="display:flex;gap:6px"><input class="light-input" name="message" placeholder="Type a message…" required><button class="primary-button">Send</button></form>` )+'<p class="muted small">No SMS or network messages are sent.</p>'; break;
      case 'browser':
        html=commonHeader()+card(`<div style="font-size:24px;font-weight:800;color:#167fb5">SE Search</div><p class="muted" style="margin:5px 0 12px">OpenOS local browser demo</p><form id="web-form"><input name="query" class="light-input" placeholder="Search or enter address"><button class="primary-button" style="margin-top:8px">Go</button></form><div id="web-result" class="app-card" style="margin-top:12px">Welcome to the local OpenOS demo browser. External internet access is disabled.</div>`); break;
      case 'music':
        html=commonHeader()+card(`<div style="text-align:center;padding:12px"><div style="height:150px;border-radius:14px;background:linear-gradient(145deg,#9b66b6,#1b3d67);display:grid;place-items:center;font-size:55px;color:white">♫</div><h3 style="font-size:19px;margin:12px 0 4px">OpenOS Radio</h3><p class="muted">Demo player · no audio stream</p><button class="primary-button" style="margin-top:8px" data-action="music-toggle">${state.musicPlaying?'Ⅱ Pause':'▶ Play demo'}</button><p class="muted small">${state.musicPlaying?'Demo playback state active':'Ready to play'}</p></div>`); break;
      case 'photos':
        html=commonHeader()+`<div class="row" style="margin-bottom:12px"><b style="font-size:17px">Photos</b><span class="muted">${4+state.photos} items</span></div><div class="tile-grid"><div class="photo-tile">🏞️</div><div class="photo-tile photo-b">🌅</div><div class="photo-tile photo-c">🌿</div><div class="photo-tile photo-d">🌌</div>${Array.from({length:state.photos},(_,index)=>`<div class="photo-tile">📷<span class="small">Demo ${index+1}</span></div>`).join('')}</div><button class="primary-button" style="margin-top:12px" data-action="open-app" data-app="camera">Open camera</button><p class="muted small" style="margin-top:9px">Sample gallery. No real device photos are accessed.</p>`; break;
      case 'camera':
        html=commonHeader()+`<div class="camera-view"><div style="font-size:44px">◉</div><b>Camera preview</b><span class="small" style="color:#bed2e1">Camera hardware is not connected</span><button data-action="capture-photo" style="width:62px;height:62px;border:5px solid #b5cad8;border-radius:50%;background:white;color:#18283b;font-size:20px">●</button><span class="small" style="color:#adbfce">Take a demo photo</span></div>`; break;
      case 'settings':
        html=commonHeader()+card(`<b>Device profile</b><div class="muted" style="margin-top:5px">iPhone SE (2nd generation) · 2020</div><div class="muted small" style="margin-top:4px">A13 Bionic · 4.7-inch display</div>`)+card(`<b>Connectivity</b>${[['wifi','Wi-Fi'],['bluetooth','Bluetooth'],['airplane','Airplane mode']].map(([key,label])=>`<div class="row" style="padding-top:12px"><span>${label}</span><button class="toggle ${state.toggles[key]?'on':''}" data-action="toggle" data-key="${key}" aria-label="Toggle ${label}"></button></div>`).join('')}`)+card(`<b>Personalization</b><p class="muted small" style="margin:6px 0">Wallpaper</p><div class="row"><button class="secondary-button" data-action="wallpaper" data-value="0">Ocean</button><button class="secondary-button" data-action="wallpaper" data-value="1">Violet</button><button class="secondary-button" data-action="wallpaper" data-value="2">Forest</button></div>`)+card(`<b>Display brightness</b><div class="row"><span>Brightness</span><b>${state.brightness}%</b></div><input class="slider" type="range" min="15" max="100" value="${state.brightness}" data-action="brightness" style="width:100%;margin-top:8px">`)+card(`<b>Device name</b><input id="username-input" class="light-input" style="margin-top:8px" value="${escapeHTML(state.username)}"><button class="primary-button" style="margin-top:8px" data-action="save-username">Save name</button>`)+card(`<b>Privacy & storage</b><p class="muted small" style="margin:6px 0">Demo notes and virtual files stay in memory while the app is open. They disappear when the app closes or reloads.</p><button class="danger-button" data-action="clear-session-data">Clear session data</button>`)+card(`<b>System</b><div class="row"><span>Restart interface</span><button class="secondary-button" data-action="restart-ui">Restart</button></div><div class="row"><span>Power off</span><button class="secondary-button" data-action="shutdown">Power off</button></div>`); break;
      case 'files':
        html=commonHeader()+`<div class="row" style="margin-bottom:10px"><b style="font-size:17px">Files</b><button class="primary-button" data-action="new-file">＋ New file</button></div>${card(`<div id="file-list">${Object.keys(state.files).map((name)=>`<div class="file-row"><span>📄 ${escapeHTML(name)}</span><button class="secondary-button" data-action="open-file" data-file="${escapeHTML(name)}">Open</button></div>`).join('')}</div>`)}<div id="file-editor" class="app-card hidden"><div class="row"><b id="file-name">File</b><button class="primary-button" data-action="save-file">Save</button></div><textarea id="file-text" class="light-input" rows="8" style="margin-top:8px;font-family:monospace"></textarea></div><p class="muted small">Virtual files stay in memory while the app is open; they are not uploaded or saved persistently.</p>`; break;
      case 'notes':
        html=commonHeader()+`<div class="row" style="margin-bottom:10px"><b style="font-size:17px">Notes</b><button class="primary-button" data-action="save-note">Save note</button></div><textarea id="notes-text" class="light-input" rows="17">${escapeHTML(state.notes)}</textarea><p class="muted small" style="margin-top:8px">Held in memory for this session only; reload or close the app to clear it.</p>`; break;
      case 'calendar': {
        const now=new Date(), days=['S','M','T','W','T','F','S'];
        html=commonHeader()+card(`<div style="font-size:20px;font-weight:750">${now.toLocaleDateString([],{month:'long',year:'numeric'})}</div><div class="tile-grid" style="grid-template-columns:repeat(7,1fr);gap:2px;margin-top:12px">${days.map((day)=>`<div style="text-align:center;padding:8px 0;color:#718399">${day}</div>`).join('')}${Array.from({length:new Date(now.getFullYear(),now.getMonth(),1).getDay()},()=>'<div></div>').join('')}${Array.from({length:new Date(now.getFullYear(),now.getMonth()+1,0).getDate()},(_,index)=>`<div style="text-align:center;padding:8px 0;border-radius:8px;${index+1===now.getDate()?'background:#168bc8;color:white;font-weight:700':''}">${index+1}</div>`).join('')}</div>`)+card('<b>Today</b><p class="muted" style="margin-top:6px">No events scheduled in this demo calendar.</p>'); break;
      }
      case 'clock':
        html=commonHeader()+card(`<div style="text-align:center;padding:15px"><div class="muted">CURRENT TIME</div><div id="clock-big" style="font-size:37px;font-weight:300;margin:10px 0">${new Date().toLocaleTimeString([],{hour:'2-digit',minute:'2-digit',second:'2-digit'})}</div>${new Date().toLocaleDateString([],{weekday:'long',month:'long',day:'numeric'})}</div>`)+card(`<b>Stopwatch</b><div id="stopwatch-value" style="font-size:28px;text-align:center;margin:12px">00:00.0</div><div class="row"><button class="primary-button" data-action="stopwatch-toggle">${state.stopwatchStarted?'Pause':'Start'}</button><button class="secondary-button" data-action="stopwatch-reset">Reset</button></div>`); break;
      case 'calculator':
        html=commonHeader()+card(`<div class="small muted" style="text-align:right">CALCULATOR</div><div id="calc-display" style="font-size:31px;text-align:right;padding:15px 3px;overflow-wrap:anywhere">${escapeHTML(state.calc.display)}</div><div class="calc-grid">${['C','÷','×','⌫','7','8','9','−','4','5','6','+','1','2','3','=','0','.','±'].map((key)=>`<button class="${key==='='?'equals':''}" data-action="calculator-key" data-key="${key}">${key}</button>`).join('')}</div>`); break;
      case 'weather':
        html=commonHeader()+card('<div style="text-align:center;padding:19px"><div style="font-size:48px">☀️</div><div style="font-size:36px;font-weight:300">72°</div><b>Demo forecast</b><p class="muted">Weather data is illustrative, not live.</p></div>')+card('<b>Conditions</b><div class="row" style="margin-top:9px"><span>Feels like</span><b>72°</b></div><div class="row"><span>Wind</span><b>5 mph</b></div><div class="row"><span>Humidity</span><b>40%</b></div>'); break;
      case 'contacts':
        html=commonHeader()+`<div class="row" style="margin-bottom:10px"><b style="font-size:17px">Contacts</b><span class="muted">2 demo entries</span></div>${[['Alex Morgan','555-0101'],['Maya Lee','555-0102']].map(([name,number])=>card(`<div class="row"><div><b>👤 ${name}</b><div class="muted small">${number}</div></div><button class="secondary-button" data-action="contact-call" data-name="${name}">Call</button></div>`)).join('')}<p class="muted small">Sample contacts only.</p>`; break;
      case 'store':
        html=commonHeader()+card('<b style="font-size:17px">OpenOS App Catalog</b><p class="muted small" style="margin-top:5px">A local catalog of planned applications. Nothing is downloaded.</p>')+[['🧭','Maps','Coming soon'],['🔐','Security Center','Planned'],['📚','Books','Planned'],['🎙️','Voice Recorder','Planned']].map(([icon,name,status])=>card(`<div class="row"><div><b>${icon} ${name}</b><div class="muted small">${status}</div></div><button class="secondary-button" data-action="catalog-details" data-name="${name}">Details</button></div>`)).join(''); break;
      case 'about':
        html=commonHeader()+card('<div style="text-align:center;padding:12px"><div style="font-size:34px;color:#168bc8">◈</div><b style="font-size:21px">SE OpenOS</b><div class="muted">Alpha 3.5 · Installable interface</div></div>')+card('<b>Hardware target</b><div class="row"><span class="muted">Device</span><b>iPhone SE 2020</b></div><div class="row"><span class="muted">Processor</span><b>A13 Bionic</b></div><div class="row"><span class="muted">Display</span><b>4.7 inches</b></div><div class="row"><span class="muted">Resolution</span><b>1334 × 750</b></div><div class="row"><span class="muted">Architecture</span><b>ARM64 / arm64e</b></div><div class="row"><span class="muted">Model</span><b>iPhone12,8</b></div>')+card('<b>Project status</b><p class="muted" style="margin-top:7px">This build is a Progressive Web App that can be added to the iPhone Home Screen. It is not a native firmware image, bootable kernel, or SpringBoard replacement. The separate ARM64 kernel folder is an early compile-tested scaffold.</p>'); break;
    }
    body.innerHTML=html;
  }
  function renderSearchResults(query) {
    const matches=APP_LIST.filter((app)=>app[2].toLowerCase().includes(query.toLowerCase()));
    $('#search-results').innerHTML=matches.map((app)=>`<button class="search-result" data-action="open-app" data-app="${app[0]}"><span>${app[1]}</span><b>${app[2]}</b></button>`).join('') || '<p>No matching applications.</p>';
  }
  function calculatorKey(key) {
    const calc=state.calc;
    if(key==='C'){calc.display='0';calc.first=null;calc.operator=null;calc.reset=false;}
    else if('0123456789.'.includes(key)){if(calc.reset){calc.display='0';calc.reset=false;}if(key==='.'&&calc.display.includes('.'))return;calc.display=calc.display==='0'&&key!=='.'?key:calc.display+key;}
    else if(key==='±')calc.display=String(-Number(calc.display));
    else if(key==='⌫')calc.display=calc.display.length>1?calc.display.slice(0,-1):'0';
    else if(['+','−','×','÷'].includes(key)){calc.first=Number(calc.display);calc.operator=key;calc.reset=true;}
    else if(key==='='&&calc.operator&&calc.first!==null){const a=calc.first,b=Number(calc.display);let result=calc.operator==='+'?a+b:calc.operator==='−'?a-b:calc.operator==='×'?a*b:b===0?NaN:a/b;calc.display=Number.isFinite(result)?String(Number(result.toFixed(8))):'Error';calc.first=null;calc.operator=null;calc.reset=true;}
    const display=$('#calc-display');if(display)display.textContent=calc.display;
  }
  function showPowerOff(){hideOverlays();$('#home-screen').classList.add('hidden');$('#app-screen').classList.add('hidden');$('#lock-screen').classList.add('hidden');$('#power-screen').classList.remove('hidden');state.view='off';$('#app-state').textContent='POWERED OFF';}
  function powerOn(){ $('#power-screen').classList.add('hidden');showLock();showToast('SE OpenOS interface started'); }

  document.addEventListener('click',(event)=>{
    const button=event.target.closest('[data-action]');if(!button)return;
    const action=button.dataset.action;
    if(action==='open-app')openApp(button.dataset.app);
    else if(action==='unlock')showHome();
    else if(action==='home'||action==='home-button')showHome();
    else if(action==='lock')showLock();
    else if(action==='open-control')showOverlay('control-center');
    else if(action==='open-notifications')showOverlay('notification-center');
    else if(action==='open-search')showOverlay('search-overlay');
    else if(action==='close-overlays')hideOverlays();
    else if(action==='toggle'){
      const key=button.dataset.key;state.toggles[key]=!state.toggles[key];
      if(key==='airplane'&&state.toggles.airplane)state.toggles.wifi=false;
      renderControls();if(state.app==='settings')renderApp('settings');showToast(key+' '+(state.toggles[key]?'enabled':'disabled'));
    }
    else if(action==='clear-notifications'){state.notifications=[];renderNotifications();}
    else if(action==='wallpaper'){state.wallpaper=Number(button.dataset.value);save('wallpaper',state.wallpaper);applyWallpaper();showToast('Wallpaper updated');}
    else if(action==='digit'){state.dial+=button.dataset.value;renderApp('phone');}
    else if(action==='erase-digit'){state.dial=state.dial.slice(0,-1);renderApp('phone');}
    else if(action==='call'||action==='demo-call'||action==='contact-call'){const target=action==='contact-call'?button.dataset.name:(state.dial||'Demo contact');notify('Phone','Simulated call to '+target);showToast('Demo call only — no call was placed');}
    else if(action==='music-toggle'){state.musicPlaying=!state.musicPlaying;renderApp('music');}
    else if(action==='capture-photo'){state.photos++;notify('Camera','Demo photo added to Photos');showToast('Demo photo created');}
    else if(action==='new-file'){
      const name='new-file-'+(Object.keys(state.files).length+1)+'.txt';if(state.files[name]){showToast('That file already exists');return;}state.files[name]='New virtual file.\n';save('files',state.files);renderApp('files');showToast(name+' created');
    }
    else if(action==='open-file'){
      const name=button.dataset.file;state.editingFile=name;$('#file-editor').classList.remove('hidden');$('#file-name').textContent=name;$('#file-text').value=state.files[name];
    }
    else if(action==='save-file'){
      if(state.editingFile){state.files[state.editingFile]=$('#file-text').value;save('files',state.files);showToast('Virtual file saved for this session');}
    }
    else if(action==='save-note'){state.notes=$('#notes-text').value;save('notes',state.notes);showToast('Note saved for this session');}
    else if(action==='save-username'){state.username=$('#username-input').value.trim()||'OpenOS user';save('username',state.username);showToast('Device profile name updated for this session');}
    else if(action==='clear-session-data'){
      if(!window.confirm('Clear SE OpenOS notes, virtual files, and appearance settings from this session?'))return;
      storage.clear();state.notes='Welcome to SE OpenOS!';state.files={...DEFAULT_FILES};state.wallpaper=0;state.username='OpenOS user';state.brightness=80;state.volume=60;applyWallpaper();showToast('Session content cleared');renderApp('settings');
    }
    else if(action==='restart-ui'){state.musicPlaying=false;showLock();showToast('Interface restarted');}
    else if(action==='shutdown')showPowerOff();
    else if(action==='power-on')powerOn();
    else if(action==='calculator-key')calculatorKey(button.dataset.key);
    else if(action==='stopwatch-toggle'){if(state.stopwatchStarted){state.stopwatchElapsed+=Date.now()-state.stopwatchStarted;state.stopwatchStarted=0;}else state.stopwatchStarted=Date.now();renderApp('clock');}
    else if(action==='stopwatch-reset'){state.stopwatchElapsed=0;state.stopwatchStarted=0;renderApp('clock');}
    else if(action==='catalog-details')showToast(button.dataset.name+' is on the project roadmap');
  });
  document.addEventListener('submit',(event)=>{
    if(event.target.id==='message-form'){
      event.preventDefault();const input=event.target.elements.message;const text=input.value.trim();if(!text)return;
      state.messages.push({text,out:true},{text:'Message received in the local demo.',out:false});renderApp('messages');
    }
    if(event.target.id==='web-form'){
      event.preventDefault();const query=event.target.elements.query.value.trim();const result=$('#web-result');
      result.innerHTML=query?`<b>Local demo search</b><p style="margin-top:6px">This prototype is offline. Your search for “${escapeHTML(query)}” was not sent anywhere.</p>`:'Enter a search term.';
    }
  });
  document.addEventListener('input',(event)=>{
    if(event.target.id==='brightness-slider'){state.brightness=Number(event.target.value);$('#brightness-value').textContent=state.brightness+'%';save('brightness',state.brightness);}
    if(event.target.id==='volume-slider'){state.volume=Number(event.target.value);$('#volume-value').textContent=state.volume+'%';save('volume',state.volume);}
    if(event.target.dataset.action==='brightness'){state.brightness=Number(event.target.value);save('brightness',state.brightness);}
    if(event.target.id==='app-search')renderSearchResults(event.target.value);
  });
  $('#unlock-button').addEventListener('click',showHome);
  $('#app-back').addEventListener('click',showHome);
  $('#control-open').addEventListener('click',()=>showOverlay('control-center'));
  $('#notifications-open').addEventListener('click',()=>showOverlay('notification-center'));
  $('#clear-notifications').addEventListener('click',()=>{state.notifications=[];renderNotifications();});
  $('#power-on').addEventListener('click',powerOn);
  $('#app-search').addEventListener('input',(event)=>renderSearchResults(event.target.value));

  let touchStart=null;
  $('#screen').addEventListener('touchstart',(event)=>{const touch=event.touches[0];touchStart={x:touch.clientX,y:touch.clientY};},{passive:true});
  $('#screen').addEventListener('touchend',(event)=>{
    if(!touchStart)return;const touch=event.changedTouches[0];const dx=touch.clientX-touchStart.x,dy=touch.clientY-touchStart.y;
    if(Math.abs(dy)>45){if(dy<0&&state.view==='lock')showHome();else if(dy>0&&touchStart.y<70)showOverlay('control-center');}
    touchStart=null;
  },{passive:true});

  applyWallpaper();renderHome();updateClock();showLock();setInterval(updateClock,1000);
  if('serviceWorker' in navigator && (location.protocol==='https:' || location.hostname==='localhost')){
    window.addEventListener('load',()=>navigator.serviceWorker.register('./sw.js').catch((error)=>console.warn('Offline cache registration failed:',error)));
  }
})();
