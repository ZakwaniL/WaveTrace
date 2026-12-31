// 界面只接收白名单消息。界面不打开端口，也不把设备文本作为 HTML 执行。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const api = window.chrome.webview;
    const mac = api.platform === 'mac';
    window.wtKeys = {
        pressed: event => event.ctrlKey || (mac && event.metaKey),
        label: text => mac ? text.replace(/\bCtrl\b/g, '⌘').replace(/\bAlt\b/g, '⌥') : text
    };
    const post = (type, props = {}) => api.postMessage({type, ...props});
    // 只记录内嵌脚本位置，不转发错误原文、堆栈或 Promise 的值。
    window.addEventListener('error', e => post('diagnostics', {
        action:'scriptError', line:e.lineno, column:e.colno
    }));
    window.addEventListener('unhandledrejection', () => post('diagnostics', {action:'rejection'}));
    $('cliAccess').onchange = e => post('cliAccess',{mode:e.target.value});
    const about = $('about'), info = $('aboutPanel'), consent = $('logConsent'), logSwitch = $('logEnabled');
    const showAbout = visible => {
        info.hidden = !visible;
        about.setAttribute('aria-expanded', String(visible));
        if (visible) post('diagnostics', {action:'status'});
    };
    about.onclick = () => showAbout(info.hidden);
    $('aboutGithub').onclick = () => post('aboutGithub');
    document.addEventListener('pointerdown', e => {
        if (!info.hidden && !info.parentElement.contains(e.target)) showAbout(false);
    });
    document.addEventListener('focusin', e => {
        if (!info.hidden && !info.parentElement.contains(e.target)) showAbout(false);
    });
    document.addEventListener('keydown', e => {
        if (e.key === 'Escape' && !info.hidden) {
            e.preventDefault();
            showAbout(false);
            about.focus();
        }
    });
    const chooseLogs = enabled => {
        if (consent.open) consent.close();
        post('diagnostics', {action:'set', enabled});
    };
    $('acceptLogs').onclick = () => chooseLogs(true);
    $('declineLogs').onclick = consent.querySelector('.close').onclick = () => chooseLogs(false);
    consent.oncancel = e => { e.preventDefault(); chooseLogs(false); };
    logSwitch.onchange = () => chooseLogs(logSwitch.checked);
    function showDiagnostics(msg) {
        updates.setTemporary(!!msg.temporary);
        logSwitch.checked = !!msg.enabled;
        logSwitch.disabled = !!msg.temporary;
        $('openLogDir').disabled = $('exportLogs').disabled = !msg.available;
        $('logHint').textContent = msg.temporary
            ? '日志设置跟随主窗口，请在普通窗口中更改。'
            : msg.enabled ? '仅在本机保留最近 7 天的记录，不会自动上传。'
            : msg.available ? '已停止记录，已有日志将在保留满 7 天后自动清理。'
            : '开启后仅在本机保留 7 天，方便回看操作和排查异常。';
        if (msg.prompt && !msg.temporary) {
            if (!consent.open) consent.showModal();
        } else if (consent.open) consent.close();
    }
    $('openLogDir').onclick = () => post('diagnostics', {action:'open'});
    $('exportLogs').onclick = () => post('diagnostics', {action:'export'});
    const all = selector => [...document.querySelectorAll(selector)];
    const text = (id, value) => { if ($(id).textContent !== value) $(id).textContent = value; };
    const size = bytes => bytes < 1024 ? bytes + ' B' :
        bytes < 1048576 ? (bytes / 1024).toFixed(1) + ' KB' : (bytes / 1048576).toFixed(2) + ' MB';
    const dialog = $('connection');
    const modes = {
        auto: '自动解析', text: '文本遥测', template: '文本模板', justfloat: 'JustFloat',
        binary: '自定义二进制', 'modbus-rtu': 'Modbus RTU',
        'modbus-ascii': 'Modbus ASCII', 'modbus-tcp': 'Modbus TCP'
    };

    let state = {}, toastTimer, dropped = 0, lastOrientation = 0;
    function toast(message, error = false) {
        const node = $('toast');
        const current = document.querySelector("dialog[open]");
        if (current) current.append(node);
        else document.body.append(node);
        node.textContent = message;
        node.classList.toggle('error', error);
        node.hidden = false;
        clearTimeout(toastTimer);
        toastTimer = setTimeout(() => { node.hidden = true; }, 3300);
    }

    // 单独视图的第一次点击不能立即移走第二次点击的目标。双击仍可查看详情或恢复实时。
    let linkedTimer;
    const cancelLink = () => clearTimeout(linkedTimer);
    function linked(select, target = 'scope') {
        return id => {
            cancelLink();
            // 波形可见时直接联动。只有定位需要改变布局时才等待双击。
            if (panes.view === 'terminal' && !panes.has(target))
                linkedTimer = setTimeout(() => select(id), 320);
            else select(id);
        };
    }
    for (const event of ['pointerdown','dblclick','wheel','keydown'])
        document.addEventListener(event, cancelLink, {capture:true, passive:true});
    const attitude = new AxisView($('triad'));
    const scope = new ScopeView($('plot'), linked(id => {
        const source = terminal.raw && scope.cursor?.id === id ? (scope.cursor.batch ?? id) : id;
        if (!terminal.reveal(source)) toast('对应报文已超出终端预览范围');
        else panes.revealLog();
    },'terminal'));
    const terminal = new TerminalView(post, toast, linked(id => {
        if ((studio.page === 3 && studio.split) || terminal.visible.get(id)?.item.dir === 'ERR') {
            post('frame', {id, action: 'plot'});
            return;
        }
        if (!scope.reveal(id, terminal.raw)) toast('这条报文没有可定位的采样值');
        else if (!panes.has('scope')) panes.toggle('scope');
    }));
    const mqtt = new MqttView(post, toast);
    const channels = new ChannelViews(post, toast);
    const spectrum = new SpectrumView(post, toast);
    const serialRate = new SerialRateView(() => state, post);
    const eda = new EdaStudio(post, screen, toast);
    const http = new HttpStudio(post, toast, size);
    const labs = new ToolLabs(post, toast);

    function updateAngles() {
        const angles = attitude.angles;
        for (const key of ['roll', 'pitch', 'yaw']) {
            const degrees = Math.abs(angles[key]) < .005 ? 0 : angles[key];
            text(key, attitude.valid ? degrees.toFixed(2) + '°' : '—');
        }
        text('axisMode', !attitude.valid ? '等待数据' :
            performance.now() - lastOrientation > 2000 ? '保留末帧' : attitude.mode);
        $('axisZero').disabled = !attitude.valid;
        $('axisZero').classList.toggle('on', attitude.relative);
        text('axisZero', attitude.relative ? '取消归零' : '归零');
    }

    let cli;
    const panes = new Panes(post, () => {
        cancelLink();
        cli?.visit();
        $('channelList').hidden = true;
        requestAnimationFrame(() => { scope.draw(); attitude.draw(); });
    });

    let spectrumSuspended = false;
    function screen(view, notify = true, quiet = false) {
        cancelLink();
        if (panes.view === 'eda' && view !== 'eda') eda.leave();
        labs.show(view);
        const suspend = view !== 'terminal' && panes.has('spectrum');
        if (suspend !== spectrumSuspended) {
            spectrumSuspended = suspend;
            post('options', {spectrumVisible:!suspend});
        }
        if (notify && $('panels').dataset.screen === 'studio') {
            studio.leaving = true;
            post('page', {group: -1});
        }
        $('panels').dataset.screen = view;
        $('channelList').hidden = true;
        panes.refresh();
        workbenchMotion.select(view, studio.selection(view));
        if (view === 'mqtt') mqtt.render();
        if (view === 'serialRate') serialRate.open();
        if (view === 'eda') eda.open(quiet);
        if (view === 'http') http.open();
        channels.show(view);
        cli?.visit();
        requestAnimationFrame(() => { scope.draw(); attitude.draw(); });
    }

    const studio = new Studio(post, screen, key => {
        if (['terminal','scope','axis','spectrum'].includes(key)) {
            if (panes.view !== 'terminal') screen('terminal');
            if (!panes.has(key)) panes.toggle(key);
            return;
        }
        if (key === 'protocol' || key === 'sender') {
            const button = $(key === 'protocol' ? 'editProtocol' : 'advanced');
            if (button.disabled) return toast('当前状态下此功能不可用');
            button.click();
            return;
        }
        if (http.active || http.batch) return toast('请等待当前 HTTP 请求完成');
        if (panes.view !== 'http') screen('http');
        if (key === 'scripts') {
            http.zoom('');
            http.select('scripts');
        } else $({history:'htHistory',collection:'htLibrary',curl:'htCurl'}[key]).click();
    });
    labs.pages.rtos.navigate = key => {
        if (key !== 'terminal') return studio.openTool(key);
        screen('terminal');
        if (!state.active && !state.replay) $('connect').click();
    };
    for (const id of ['mqClientMode','mqServerMode','mqUseLocal','rateEstimate','rateLive','edaCollection','edaLocal'])
        $(id).addEventListener('click',() => studio.refreshSelection());
    function page(group, tab = 0) {
        if (dialog.open) dialog.close();
        post('page', {group, tab});
    }

    all('button[data-screen]').forEach(b => { b.onclick = () => screen(b.dataset.screen); });
    all('button[data-page]:not(#catalog button)').forEach(b => { b.onclick = () => page(+b.dataset.page, Number(b.dataset.tab || 0)); });
    const designs = new Designs(post, scope, attitude);
    const updates = new UpdatePanel(post, size);
    $('showReleaseNotes').onclick = () => {
        showAbout(false);
        about.focus();
        updates.openNotes();
    };
    $('newSession').onclick = () => post('newSession');
    $('axisHome').onclick = () => attitude.home();
    $('axisZero').onclick = () => { attitude.zero(); updateAngles(); };
    const quickCheck = $('quickCheck');
    const closeQuickCheck = e => {
        if (quickCheck.open && !quickCheck.contains(e.target)) quickCheck.open = false;
    };
    document.addEventListener('pointerdown', closeQuickCheck);
    document.addEventListener('focusin', closeQuickCheck);
    $('bytes').oninput = () => {
        text('byteSize', '');
        for (const id of ['crc16','crc32','lrc']) text(id, '—');
    };
    function calculate() {
        $('bytes').oninput();
        post('crc', {hex: $('bytes').value});
    }
    $('calc').onclick = calculate;
    $('bytes').onkeydown = event => {
        if (event.key === 'Enter' && !event.shiftKey) {
            event.preventDefault();
            calculate();
        }
    };
    for (const [key, label] of Object.entries(modes)) $('mode').add(new Option(label, key));
    $('mode').onchange = () => post('mode', {mode: $('mode').value});
    $('record').onclick = () => post('record');
    const share = setupShare();
    function setupShare() {
        const panel = $('shareDialog'), form = $('shareForm'), port = $('sharePort');
        const run = $('shareRun'), manual = $('shareManual'), trigger = $('share');
        const streams = [['raw', 'shareRaw'], ['parsed', 'shareParsed']];
        const addresses = new Map();
        let running = false, pending = false, copied, copyTimer;

        function hint() {
            const mode = form.elements.stream.value;
            $('shareRawHint').hidden = mode === 'parsed';
            $('shareParsedHint').hidden = mode === 'raw';
        }
        function error(message = '', invalid = false) {
            text('shareError', message);
            $('shareError').hidden = !message;
            port.setAttribute('aria-invalid', String(invalid));
        }
        function lock(waiting) {
            pending = waiting;
            port.disabled = $('shareMode').disabled = running || pending;
            run.disabled = pending;
            run.classList.toggle('primary', !running);
            run.classList.toggle('stop', running);
            text('shareRun', running ? (pending ? '正在停止…' : '停止共享') : (pending ? '正在启动…' : '启动共享'));
        }
        function clearManual() {
            manual.value = '';
            manual.hidden = true;
        }
        function resetCopy() {
            clearTimeout(copyTimer);
            if (copied) copied.textContent = '复制地址';
            copied = null;
            clearManual();
        }
        manual.onblur = resetCopy;
        // 平时仅显示掩码。只有用户主动复制且浏览器拒绝写入剪贴板时，才留下选中的原地址。
        for (const [name, id] of streams) {
            const button = $(id).querySelector('button');
            button.onclick = () => {
                const url = addresses.get(name);
                if (!url || !running || pending) return;
                resetCopy();
                manual.value = url;
                manual.hidden = false;
                manual.focus();
                manual.select();
                let ok = false;
                try { ok = document.execCommand('copy'); } catch {}
                if (ok) {
                    clearManual();
                    button.focus();
                }
                copied = button.querySelector('span');
                copied.textContent = ok ? '已复制' : wtKeys.label('已选中，按 Ctrl+C 复制');
                if (ok) copyTimer = setTimeout(resetCopy, 1800);
            };
        }
        trigger.onclick = () => {
            panel.showModal();
            if (!running) port.select();
            post('share', {action:'status'});
        };
        panel.querySelector('.close').onclick = () => panel.close();
        panel.onclose = () => {
            addresses.clear();
            resetCopy();
            $('shareStreams').hidden = true;
            trigger.focus();
        };
        port.oninput = () => error();
        $('shareMode').onchange = () => { hint(); error(); };
        form.onsubmit = event => {
            event.preventDefault();
            if (pending || document.activeElement === manual) return;
            if (!running && (!port.validity.valid || !/^\d+$/.test(port.value))) {
                error('请输入 1 至 65535 之间的整数端口号', true);
                port.focus();
                return;
            }
            error();
            lock(true);
            post('share', running ? {action:'stop'} :
                {action:'start', port:port.valueAsNumber, mode:form.elements.stream.value});
        };
        return msg => {
            running = !!msg.running;
            trigger.classList.toggle('on', running);
            text('shareLabel', running ? '共享中' : '共享');
            if (!panel.open) return;
            if (running) {
                port.value = msg.port;
                form.elements.stream.value = msg.mode;
            }
            lock(false);
            hint();
            text('shareState', running ? '共享中' : '未启动');
            $('shareState').classList.toggle('live', running);
            error(msg.error);
            if (!running || (manual.value && ![msg.rawUrl, msg.parsedUrl].includes(manual.value))) resetCopy();
            $('shareStreams').hidden = !running;
            for (const [name, id] of streams) {
                const url = running && msg[name + 'Url'];
                $(id).hidden = !url;
                if (!url) {
                    addresses.delete(name);
                    continue;
                }
                addresses.set(name, url);
                const link = $(id).querySelector('code');
                const masked = 'ws://127.0.0.1:' + msg.port + '/' + name + '/••••••';
                if (link.textContent !== masked) link.textContent = masked;
                text(id + 'Stats', '在线 ' + msg[name + 'Clients'] + '　已发送 ' + msg[name + 'Count'] + ' 条');
            }
            $('shareDropped').hidden = !msg.dropped;
            if (msg.dropped) text('shareDropped', '已丢弃 ' + msg.dropped + ' 条消息');
        };
    }
    $('clearAll').querySelector('.close').onclick = () => $('clearAll').close();
    $('confirmClear').onclick = () => { $('clearAll').close(); post('clear'); };

    const quickBaud = new BaudControl($('quickBaud'), 'baud');
    function updateSerialButton() {
        $('openSerial').disabled = !$('port').value || !$('baud').validity.valid;
    }

    function ports(names) {
        const port = $('port');
        const selected = dialog.open ? port.value : state.port;
        port.replaceChildren(new Option(names.length ? '请选择串口' : '未发现串口', ''));
        for (const name of names) port.add(new Option(name, name));
        if (names.includes(selected)) port.value = selected;
        updateSerialButton();
    }

    function openConnection() {
        if (state.replay || state.active) return;
        if ($('panels').dataset.screen !== 'terminal') screen('terminal');
        // 只由终端页发起串口连接，不复用上次活动的数据源。
        quickBaud.render(state.baud, false, (value, valid, commit) => {
            updateSerialButton();
            // 编辑途中不发送残缺的速率。选定预设或结束输入后再同步到本机配置。
            if (valid && commit) post('baud', {baud: Number(value)});
        });
        for (const key of ['bits','stop','parity','flow']) {
            if (state[key]) $(key).value = state[key];
        }
        $('port').value = state.port || '';
        $('openSerial').disabled = true;
        post('ports');
        dialog.showModal();
    }
    $('port').onchange = updateSerialButton;
    $('connect').onclick = () => {
        if (state.active) {
            if (state.source === 'serial') post('disconnect');
            return;
        }
        openConnection();
    };
    function toggleCurrent() {
        if (state.replay) return;
        if (channels.current) return channels.current.connect.click();
        const view = $('panels').dataset.screen;
        if (view === 'mqtt') return $(mqtt.broker.visible ? 'mqRun' : 'mqConnect').click();
        if (view === 'studio' && studio.page === 7) return $('openDevice').click();
        if (view === 'terminal') $('connect').click();
    }
    $('refresh').onclick = () => post('ports');
    dialog.querySelector('.close').onclick = () => dialog.close();
    $('openSerial').onclick = () => {
        if (!quickBaud.validate() || !$('port').value) return;
        post('connect', {
            port: $('port').value, baud: Number($('baud').value), bits: Number($('bits').value),
            stop: Number($('stop').value), parity: $('parity').value, flow: $('flow').value
        });
    };

    function paintState(s) {
        if (s.baudRates) BaudControl.configure(s);
        if (s.design !== state.design) designs.apply(s.design);
        // 新解析协议可能使用完全不同的通道，旧通道不能一直占满 16 个位置。
        if (state.mode && state.mode !== s.mode) {
            cancelLink();
            scope.reset();
            spectrum.reset();
            attitude.reset();
            updateAngles();
        }
        if (s.orientation && JSON.stringify(s.orientation) !== JSON.stringify(state.orientation)) {
            attitude.configure(s.orientation);
            scope.configure(s.orientation);
            updateAngles();
        }
        if (s.scopeTrigger) scope.syncTrigger(s.scopeTrigger);
        if (s.timebase) scope.syncTimebase(s.timebase);
        panes.sync(s,state);
        if (s.spectrum) spectrum.update(s.spectrum);
        const wasLinked = studio.split;
        studio.state(s);
        if (studio.split !== wasLinked) panes.refresh();
        state = s;
        serialRate.refresh();
        mqtt.update(s);
        channels.update(s);
        text('project', s.project || '本机配置');
        const serial = s.active && s.source === 'serial';
        const useOther = s.active && !serial;
        const source = s.replay ? '只读回放' : !s.active ? '' :
            s.caption + (serial ? ' · ' + s.baud + ' bps' : '');
        text('caption', source);
        text('terminalSource', source);
        $('terminalSource').hidden = !s.replay && !useOther;
        $('connect').hidden = $('connect').disabled = s.replay || useOther;
        const connect = $('connect');
        if (connect.classList.contains('live') !== serial) {
            connect.classList.toggle('live', serial);
            connect.querySelector('span').textContent = serial ? '断开串口' : '串口设置';
            connect.title = serial ? '断开当前串口 · F5' : wtKeys.label('选择串口与通信参数 · Ctrl+B');
            setIcon(connect.firstElementChild, serial ? 'stop' : 'plug');
        }
        dialog.querySelector('fieldset').disabled = s.active || s.replay;
        if ((s.active || s.replay) && dialog.open) dialog.close();
        const hint = $('plotHint').querySelector('p');
        const waiting = s.timebase?.skipped && !scope.samples.length
            ? '请检查时间字段 ' + s.timebase.field + ' · ' + s.timebase.reason
            : s.active || s.replay ? '等待可解析的数值通道' : '连接后显示波形';
        if (hint.textContent !== waiting) hint.textContent = waiting;
        $('record').disabled = (!s.ready && !s.recording) || s.replay;
        $('record').classList.toggle('on', s.recording);
        $('record').title = (s.recording ? '停止录制' : '录制') + wtKeys.label(' · Ctrl + R');
        $('record').querySelector('span').textContent = s.recording ? '停止录制' : '录制';
        $('mode').value = s.mode;
        $('mode').disabled = $('editProtocol').disabled = s.replay;
        text('status', s.replay ? '只读回放' : s.ready ? '已连接' : s.active ? '等待连接' : '设备离线');
        $('status').classList.toggle('live', s.ready);
        text('rx', 'RX  ' + size(s.rx));
        text('tx', 'TX  ' + size(s.tx));
        text('throughput', size(Math.round(s.rate)) + '/s');
        terminal.setState(s);
    }

    document.addEventListener('keydown', e => {
        if (e.defaultPrevented || e.repeat || e.isComposing || document.querySelector('dialog[open]')) return;
        const command = wtKeys.pressed(e);
        // Option + 数字在 macOS 上可能输入符号，优先采用数字键的物理位置。
        const digit = mac && /^Digit[1-4]$/.test(e.code) ? e.code.slice(-1) : e.key;
        if (e.key === 'Escape') {
            if (quickCheck.open && !quickCheck.hidden && panes.view === 'studio') {
                quickCheck.open = false;
                quickCheck.querySelector('summary').focus();
            } else if (!$('channelList').hidden) $('channelList').hidden = true;
            else if (!panes.escape()) {
                if (panes.view === 'studio') $('back').click();
                else if (panes.view === 'eda') { if (!eda.escape()) screen('tools'); }
                else if (panes.view === 'serialRate' || panes.view === 'http' || labs.has(panes.view)) screen('tools');
                else screen('terminal');
            }
        } else if (command && e.shiftKey && e.code === 'KeyL' && !state.replay) {
            $('clearAll').showModal();
        } else if (command && e.code === 'KeyO') post('open');
        else if (command && e.code === 'KeyN') post('newSession');
        else if (command && e.code === 'KeyJ') {
            if (studio.page === 1) screen('terminal');
            else page(1);
        } else if (command && e.key === 'Enter' && studio.page === 1 && !studio.leaving &&
                   $('panels').dataset.screen === 'studio' && state.ready && !state.replay &&
                   e.target.matches('#formContent textarea:not([readonly]):not(:disabled)')) post('transmit');
        else if (command && e.code === 'KeyB') {
            if (state.active) toast('请先断开当前连接，再配置串口');
            else openConnection();
        }
        else if (e.key === 'F1') $('help').click();
        else if (e.key === 'F5') toggleCurrent();
        else if (command && e.code === 'KeyR') $('record').click();
        else if (command && e.code === 'KeyK' && !e.altKey && !e.shiftKey) $('quickLaunch').click();
        else if (command && e.code === 'KeyF') {
            const view = $('panels').dataset.screen;
            if (!channels.current && !['terminal','tools','mqtt'].includes(view)) {
                e.preventDefault();
                $('quickLaunch').click();
                return;
            }
            panes.revealSearch();
            const field = channels.current?.search || $(view === 'tools' ? 'toolSearch' :
                view === 'mqtt' ? (mqtt.broker.visible ? 'mqServerSearch' : 'mqSearch') : 'search');
            field.focus();
            field.select();
        } else if (e.altKey && ['1','2','3','4'].includes(digit)) {
            if (digit === '4') page(5,2);
            else {
                screen('terminal');
                panes.set(['split','scope','axis'][Number(digit)-1]);
            }
        } else return;
        e.preventDefault();
    });

    cli = new CliBridge({post, screen, page, state:() => state, studio, panes, terminal,
                         scope, attitude, spectrum, serialRate, eda, http, mqtt, channels, labs});
    // 处理来自 C++ 的增量批次。reset 总在新会话首批数据之前到达。
    api.addEventListener('message', event => {
        const msg = event.data;
        if (labs.receive(msg)) return;
        switch (msg.type) {
        case 'speed': serialRate.receive(msg); break;
        case 'diagnostics': showDiagnostics(msg); break;
        case 'share': share(msg); break;
        case 'cliAccess':
            $('cliAccess').value = msg.mode;
            $('cliAccess').disabled = false;
            $('cliWindow').textContent = msg.id;
            break;
        case 'cliQuery': cli.query(msg); break;
        case 'cliHttpScript': http.cliScript(msg); break;
        case 'panel': studio.render(msg); cli.received(msg); break;
        case 'eda': eda.receive(msg); cli.received(msg); break;
        case 'http': http.receive(msg); break;
        case 'home': screen(labs.has(msg.view) || ['mqtt','tools','tcp','udp','ble','serialRate','eda','http'].includes(msg.view) ? msg.view : 'terminal', false); break;
        case 'logReset': terminal.reset(); break;
        case 'focus': panes.revealLog(); terminal.reveal(msg.id); break;
        case 'state': paintState(msg); break;
        case 'update': updates.render(msg); break;
        case 'releaseNotes': updates.setNotes(msg); break;
        case 'ports': ports(msg.ports); break;
        case 'mqttData': mqtt.append(msg); break;
        case 'mqttBroker': mqtt.broker.receive(msg); break;
        case 'channelData': channels.append(msg); break;
        case 'samplingReset':
            cancelLink();
            scope.reset();
            spectrum.reset();
            attitude.reset();
            updateAngles();
            break;
        case 'reset':
            cancelLink();
            mqtt.clear();
            channels.reset();
            dropped = 0;
            text('skip', '');
            terminal.reset();
            scope.reset();
            spectrum.reset();
            attitude.reset();
            updateAngles();
            break;
        case 'data':
            scope.update(msg.samples);
            if (attitude.update(msg.samples)) {
                lastOrientation = performance.now();
                updateAngles();
            }
            terminal.update(msg.events);
            if (msg.droppedSamples || msg.droppedEvents) {
                dropped += msg.droppedSamples + msg.droppedEvents;
                text('skip', '预览跳过 ' + dropped + ' 条');
            }
            break;
        case 'notice':
            if (msg.error) channels.stop();
            toast(msg.text, msg.error);
            break;
        case 'crc':
            text('byteSize', msg.size + ' B');
            for (const key of ['crc16', 'crc32', 'lrc']) text(key, msg[key]);
            break;
        }
    });
    setInterval(updateAngles, 1000);
    screen('terminal', false);
    if (mac) {
        document.documentElement.dataset.os = 'mac';
        for (const attr of ['title', 'placeholder', 'aria-label']) {
            for (const node of all('[' + attr + '*="Ctrl"]'))
                node.setAttribute(attr, wtKeys.label(node.getAttribute(attr)));
        }
        for (const node of all('kbd')) node.textContent = wtKeys.label(node.textContent);
        text('cliExample', '应用包的 Contents/MacOS 目录运行 ./WaveTrace-cli list');
    }
    post('ready');
})();
