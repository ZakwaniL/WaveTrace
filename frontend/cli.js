// CLI 只读取明确列出的控件，不序列化整个会话、表单、历史记录或消息对象。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const value = id => $(id).value;
    const checked = id => $(id).checked;
    const number = raw => raw != null && String(raw).trim() && Number.isFinite(+raw) ? +raw : null;
    const num = id => number(value(id));
    // 主机输入框编辑时可能被粘贴含凭据的完整 URL。
    const host = raw => typeof raw === 'string' && !/[@/?#\\]/.test(raw) ? raw : null;
    const routes = {
        projects:'0-0', sender:'1-0', protocol:'2-0', crc:'2-1', modbus:'2-2', playback:'4-0',
        bytes:'5-0', hardware:'5-1', glyph:'5-2', firmware:'5-3', debug:'5-4', bus:'5-5',
        elf:'5-6', traceLog:'5-7', automation:'6-0', can:'7-can', hid:'7-hid'
    };
    const chartNames = ['scope','axis','spectrum'];
    const webTools = ['terminal',...chartNames,'mqtt','broker','tcp','udp','ble','http','serialRate','eda','catalog',
                      'ota','bandwidth','netdiag','relay','rtos','codec','timestamp','regex'];
    const names = [...webTools,...Object.keys(routes)];

    function communication(name) {
        return {focusPane:$(name).dataset.focusPane || 'both',
            sidebarPercent:number($('split-' + name).getAttribute('aria-valuenow'))};
    }

    function messaging(mqtt) {
        const settings = mqtt.settings || {}, setup = $('mqSetup').open, subscribe = $('mqSubscription').open;
        const broker = mqtt.broker;
        return {
            mqtt:{
                ...communication('mqtt'), connected:!!mqtt.connected, ready:!!mqtt.ready,
                editingConnection:setup, broker:host(setup ? value('mqHost') : settings.broker),
                port:setup ? num('mqPort') : settings.port ?? null,
                tls:setup ? value('mqTLS') === 'tls' : !!settings.tls,
                clientId:setup ? value('mqClient') : settings.clientId ?? '',
                username:setup ? value('mqUser') : settings.username ?? '',
                version:setup ? value('mqProtocol') : settings.version ?? null,
                keepAlive:setup ? num('mqKeep') : settings.keepAlive ?? null,
                ...mqtt.extraSettings(),
                subscriptions:(settings.subscriptions || []).map(({topic,qos,state}) => ({topic,qos,state})),
                pendingSubscription:subscribe ? {topic:value('mqFilter'),qos:num('mqSubQos')} : null,
                selectedTopic:mqtt.filter, topic:value('mqTopic'), qos:num('mqQos'), retain:checked('mqRetain'),
                format:value('mqFormat'), display:value('mqDisplay'), direction:value('mqDirection'), follow:mqtt.follow
            },
            broker:{
                ...communication('mqtt'), host:value('mqListen'), port:num('mqListenPort'),
                auth:checked('mqAuth'), username:value('mqLogin'), status:broker.data.status,
                monitor:broker.peers ? 'clients' : 'events', follow:broker.follow
            }
        };
    }

    function transport(page) {
        const q = page.q;
        const common = {
            ...communication(page.name), active:!!page.active, ready:!!page.ready,
            format:q('format').value, encoding:q('encoding').value, ending:q('ending').value,
            display:q('display').value, direction:q('direction').value,
            follow:page.follow, paused:!!page.frozen, repeatOpen:!q('timing').hidden,
            repeating:!!page.timer, intervalMs:number(q('interval').value), repeatCount:number(q('times').value)
        };
        if (page.name === 'tcp') return {...common, role:page.source === 'server' ? 'server' : 'client',
            host:host(value('tcpHost')), port:num('tcpPort'), listen:host(value('tcpListen')),
            serverPort:num('tcpServerPort'), noDelay:checked('tcpNoDelay'), keepAlive:checked('tcpKeepAlive'),
            selected:page.config.selected || ''};
        if (page.name === 'udp') return {...common, bind:host(value('udpBind')), local:num('udpLocal'),
            peer:host(value('udpPeer')), port:num('udpPort'), pending:!!page.pending};
        const read = page.readable?.[$('bleReadable').selectedIndex];
        return {...common, device:value('bleDevice'), preset:value('blePreset'), service:value('bleService'),
            notify:value('bleNotify'), writable:value('bleWritable'),
            readable:read ? {service:read.service, characteristic:read.characteristic} : null};
    }

    function terminalTools({state,panes,terminal,scope,attitude,spectrum}) {
        const s = state(), editing = $('connection').open;
        const model = attitude.model, guide = scope.guides, marks = guide.values;
        return {
            terminal:{
                source:s.source, active:!!s.active, ready:!!s.ready, replay:!!s.replay, recording:!!s.recording,
                editingConnection:editing, port:editing ? value('port') : s.port,
                baud:editing ? num('baud') : s.baud, bits:editing ? num('bits') : s.bits,
                parity:editing ? value('parity') : s.parity, stop:editing ? num('stop') : s.stop,
                flow:editing ? value('flow') : s.flow, mode:value('mode'),
                display:terminal.display, encoding:value('encoding'), raw:terminal.raw, timestamps:terminal.timestamps,
                direction:value('direction'), follow:!terminal.frozen, format:value('format'), ending:value('ending'),
                layout:panes.root.dataset.layout, panes:[...panes.shown],
                splitY:number($('splitY').getAttribute('aria-valuenow'))
            },
            scope:{
                durationMs:scope.duration, offsetMs:scope.offset, split:!!scope.split, paused:!!scope.frozen,
                channels:Array.from(scope.channels, ([name,c]) => ({name,visible:c.visible})),
                guides:{enabled:!!guide.enabled, channel:guide.channel.value,
                    aMs:marks.A ?? null, bMs:marks.B ?? null, y1:marks.Y1 ?? null, y2:marks.Y2 ?? null}
            },
            axis:{
                mapping:[...model.mapping], mps:model.mps, radians:model.radians, blend:model.blend,
                relative:attitude.relative, azimuth:attitude.azimuth, tilt:attitude.tilt, zoom:attitude.zoom,
                pan:{x:attitude.pan.x,y:attitude.pan.y}, guides:!!attitude.angleGuides?.visible,
                targets:Object.fromEntries((attitude.angleGuides?.dials || []).map(d => [d.key,number(d.input.value)]))
            },
            spectrum:{
                channel:spectrum.channel.value, paused:!!spectrum.paused, guides:!!spectrum.showGuides,
                rateHz:spectrum.ready ? spectrum.limit * 2 : null,
                markersHz:spectrum.markers.map(m => spectrum.ready ? m.index * spectrum.step : null)
            }
        };
    }

    function serialSettings(rate) {
        if (!rate.mode) return {};
        return {mode:rate.mode, baud:num('rateBaud'), bits:num('rateBits'), parity:value('rateParity'),
            stop:num('rateStop'), tx:num('rateTx'), rx:rate.mode === 'round' ? num('rateRx') : 0,
            waitMs:num('rateWait'), targetHz:num('rateTarget'), lengthM:num('rateLength'),
            delayNsPerM:num('rateDelay'), bitWidthUs:num('rateWidth')};
    }

    function library(eda) {
        if (!eda.ready) return {loaded:false};
        const settings = eda.settings();
        return {loaded:true, tab:eda.local ? 'local' : 'collection', watch:eda.watch,
            watchPreferred:eda.watchPreferred, rememberLibrary:checked('edaRememberLibrary'),
            libraryPath:eda.libraryPath, output:eda.output, cadenceRoot:eda.cadenceRoot,
            kind:value('edaKind'), format:settings.format ?? null, library:settings.library,
            append:settings.append, appendIndex:eda.targetIndex, parallel:settings.parallel, english:settings.english,
            symbol:checked('edaSymbol'), footprint:checked('edaFootprint'), model:checked('edaModel'),
            merge:settings.merge, selectedCount:eda.selected.size, itemCount:eda.parts.size,
            fileCount:eda.files.length, job:eda.job};
    }

    window.CliBridge = class CliBridge {
        constructor(ui) {
            this.ui = ui;
            this.visited = new Set();
            for (const id of ['mqClientMode','mqServerMode','mqUseLocal'])
                $(id).addEventListener('click',() => this.visit());
        }

        view() {
            const {panes,studio,mqtt} = this.ui;
            if (panes.view === 'tools') return 'catalog';
            if (panes.view === 'mqtt') return mqtt.broker.visible ? 'broker' : 'mqtt';
            if (panes.view !== 'studio') return panes.view;
            if (studio.page === 3) return chartNames[studio.tab] || 'studio';
            const key = studio.page + '-' + (studio.page === 7 ? studio.deviceSource : studio.tab);
            return Object.keys(routes).find(name => routes[name] === key) || 'studio';
        }

        visit() {
            const current = this.view();
            // 页面切换走同一个入口，命令行查询或界面刷新不会重复写日志。
            if (this.lastView !== current) {
                this.lastView = current;
                if (webTools.includes(current)) this.ui.post('toolVisit', {tool:current});
            }
            this.visited.add(current);
            if (current === 'terminal')
                for (const name of this.ui.panes.shown) this.visited.add(name);
        }

        snapshot() {
            const {channels,eda,mqtt,panes,serialRate,studio} = this.ui;
            const view = this.view();
            const settings = {...terminalTools(this.ui),...messaging(mqtt),
                ...this.ui.labs.settings(),
                serialRate:serialSettings(serialRate), eda:library(eda), http:this.ui.http.settings(),
                catalog:{pins:[...studio.pins], railCollapsed:!!studio.railCollapsed}};
            for (const [name,page] of channels.pages) settings[name] = transport(page);
            const tools = {};
            for (const name of names) {
                const visible = view === 'terminal' ? panes.has(name) : view === name;
                tools[name] = {visited:this.visited.has(name),visible,...settings[name]};
            }
            return tools;
        }

        reply(id, error = '') {
            let tools = {}, view = '';
            try {
                this.visit();
                view = this.view();
                tools = this.snapshot();
            } catch {
                error = '无法读取当前工具设置';
            }
            this.ui.post('cliResult',{id,view,tools,error});
        }

        // Qt 表单及元件库须等待原生状态，避免把上一页当作已经打开的目标。
        waitFor(id, tool) {
            this.pending = {id,tool,timer:setTimeout(() => this.finish('等待工具页面超时'),1200)};
        }

        finish(error) {
            const {id,timer} = this.pending;
            clearTimeout(timer);
            this.pending = null;
            this.reply(id,error);
        }

        received(msg) {
            if (!this.pending) return;
            const {tool} = this.pending;
            if (tool === 'eda') {
                if (msg.type === 'eda' && msg.action === 'state')
                    this.finish(msg.ok === false || this.view() !== tool ? '元件库页面未就绪' : '');
            } else if (msg.type === 'panel' && !msg.modal && this.view() === tool) this.finish();
        }

        query({id,action,tool}) {
            if (typeof id !== 'string' || !id) return;
            if (action === 'inspect') return this.reply(id);
            if (action !== 'open' || !names.includes(tool)) return this.reply(id,'未知工具或操作');
            if (this.pending) return this.reply(id,'请等待上一次页面切换完成');
            const {panes,channels,mqtt,screen,studio,page} = this.ui;
            const terminal = tool === 'terminal' || chartNames.includes(tool);
            if (terminal ? panes.view === 'terminal' && panes.has(tool) : this.view() === tool)
                return this.reply(id);
            if (document.querySelector('dialog[open]')) return this.reply(id,'请先关闭当前对话框');
            if (channels.current?.timer) return this.reply(id,'请先停止定时发送');
            if (this.ui.state().replay && ['debug','traceLog','can','hid'].includes(tool))
                return this.reply(id,'当前为只读回放，请先退出回放');
            if (['can','hid'].includes(tool) && this.ui.state().active && this.ui.state().source !== tool)
                return this.reply(id,'请先断开当前数据源，或新建独立会话');
            try {
                if (Object.hasOwn(routes,tool)) {
                    this.waitFor(id,tool);
                    const key = routes[tool];
                    if (['projects','sender','protocol'].includes(tool)) page(Number(key[0]));
                    else studio.openTool(key);
                    return;
                }
                if (terminal) {
                    if (panes.view !== 'terminal') screen('terminal');
                    if (!panes.has(tool)) panes.toggle(tool);
                } else if (tool === 'eda') {
                    this.waitFor(id,tool);
                    screen('eda',true,true);
                    return;
                } else if (tool === 'mqtt' || tool === 'broker') {
                    mqtt.broker.show(tool === 'broker',true);
                    if (panes.view !== 'mqtt') screen('mqtt');
                    else studio.refreshSelection();
                } else screen(tool === 'catalog' ? 'tools' : tool);
                this.reply(id);
            } catch {
                if (this.pending) this.finish('无法打开工具页面');
                else this.reply(id,'无法打开工具页面');
            }
        }
    };
})();
