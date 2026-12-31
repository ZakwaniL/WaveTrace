// Only build the active canvas. Closing the dialog releases mesh buffers and listeners.
(() => {
    'use strict';
    const titles = {symbol:'原理图', footprint:'封装', model:'3D 模型'};
    const badges = {symbol:'partSymbol', footprint:'chip', model:'partBox'};
    const icon = name => '<i data-icon="'+name+'"></i>';
    const action = (id, glyph, label) =>
        '<button class="icon" data-do="'+id+'" aria-label="'+label+'" title="'+label+'">'+icon(glyph)+'</button>';
    const markup = `
        <div class="ev-head">
            <div class="ev-part">
                <div class="ev-mark">${icon('chip')}</div>
                <div><h2 id="ev-title"></h2><div id="ev-meta"></div></div>
            </div>
            <div id="ev-tabs" role="tablist" aria-label="元件视图">
                ${Object.entries(titles).map(([key, name]) =>
                    '<button role="tab" id="ev-'+key+'" aria-controls="ev-stage" data-tab="'+key+'">'+icon(badges[key])+name+'</button>').join('')}
            </div>
            <div class="ev-window">
                ${action('expand','expand','放大预览')}
                ${action('close','close','关闭预览')}
            </div>
        </div>
        <div class="ev-tools">
            <strong id="ev-count"></strong>
            <select id="ev-unit" aria-label="符号单元" hidden></select>
            <select id="ev-format" aria-label="在线模型格式" title="切换在线模型格式" hidden>
                <option value="obj">OBJ</option>
                <option value="step">STEP</option>
            </select>
            <button id="ev-labels" aria-pressed="true" class="quiet">标注</button>
            <div id="ev-angles" hidden>
                <button data-angle="iso">等轴</button>
                <button data-angle="front">正面</button>
                <button data-angle="top">俯视</button>
                <button data-angle="right">右侧</button>
            </div>
            <span class="ev-space"></span>
            ${action('out','minus','缩小')}
            ${action('in','plus','放大')}
            ${action('fit','partFit','适应窗口')}
            ${action('refresh','refresh','重新加载')}
        </div>
        <div id="ev-stage" role="tabpanel">
            <div id="ev-status" role="status">
                <div class="ev-progress"></div>
                <strong id="ev-message"></strong>
                <span id="ev-reason"></span>
                <button id="ev-retry">重新加载</button>
            </div>
        </div>
        <div id="ev-warning" hidden></div>
        <div class="ev-bottom">
            <span id="ev-origin"></span>
            <span id="ev-info"></span>
        </div>`;
    const tidy = (node,s) => {node.textContent = s; node.title = s;};
    const valid = id => /^C[1-9]\d{0,9}$/.test(id);

    window.EdaViewer = class EdaViewer {
        constructor(send) {
            this.send = send;
            this.step = new EdaStep(send, result => this.complete(result));
            const d = this.dialog = document.createElement('dialog');
            d.id = 'edaViewer';
            d.setAttribute('aria-labelledby','ev-title');
            d.innerHTML = markup;
            document.body.append(d);
            d.querySelectorAll('[data-icon]').forEach(i => setIcon(i, i.dataset.icon));
            const $ = this.$ = key => d.querySelector('#ev-'+key);
            const button = this.button = id => d.querySelector('[data-do="'+id+'"]');
            button('close').onclick = () => this.close();
            button('expand').onclick = () => {
                const full = d.classList.toggle('ev-full');
                this.expansion(full);
            };
            button('in').onclick = () => this.scene?.zoom(1.25);
            button('out').onclick = () => this.scene?.zoom(0.8);
            button('fit').onclick = () => this.scene?.fit();
            button('refresh').onclick = $('retry').onclick = () => {
                if (this.pending) return;
                delete this.data[this.group()];
                this.draw(true);
            };
            $('labels').onclick = () => {
                this.labels = !this.labels;
                $('labels').setAttribute('aria-pressed',String(this.labels));
                this.scene?.setLabels?.(this.labels);
            };
            $('unit').onchange = () => this.scene?.setUnit(+$('unit').value);
            $('format').onchange = () => {
                this.format = $('format').value;
                delete this.data.model;
                this.draw();
            };
            for (const a of $('angles').querySelectorAll('button'))
                a.onclick = () => this.scene?.view(a.dataset.angle);
            this.tabs = [...$('tabs').querySelectorAll('button')];
            for (const tab of this.tabs) tab.onclick = () => this.select(tab.dataset.tab);
            $('tabs').onkeydown = e => {
                const tabs = this.tabs.filter(tab => !tab.disabled);
                const delta = e.key === 'ArrowRight' ? 1 : e.key === 'ArrowLeft' ? -1 : 0;
                if (!delta) return;
                e.preventDefault();
                const index = (tabs.indexOf(e.target) + delta + tabs.length) % tabs.length;
                tabs[index].focus();
                tabs[index].click();
            };
            d.oncancel = e => { e.preventDefault(); this.close(); };
            this.resize = new ResizeObserver(() => this.scene?.resize());
        }
        get visible() { return this.dialog.open; }
        expansion(full) {
            const b = this.button('expand');
            b.title = full ? '还原预览' : '放大预览';
            b.setAttribute('aria-label',b.title);
            b.setAttribute('aria-pressed',String(full));
        }
        open(item, path, opener, {step = false, pickedStep = false} = {}) {
            if (this.visible) return;
            this.opener = opener;
            this.item = item;
            this.path = path;
            this.pickedStep = pickedStep;
            this.localModel = /\.(obj|step|stp)$/i.test(path);
            this.format = step || /\.(step|stp)$/i.test(path) ? 'step' : 'obj';
            this.$('format').value = this.format;
            this.localSource = !!path && !this.localModel;
            this.data = {};
            this.labels = true;
            this.$('labels').setAttribute('aria-pressed','true');
            this.dialog.classList.remove('ev-full');
            this.expansion(false);
            this.heading();
            for (const tab of this.tabs) {
                const model = tab.dataset.tab === 'model';
                const local = model ? this.localModel : this.localSource;
                tab.disabled = !local && !valid(item.id);
                tab.title = local ? '读取本地文件' : tab.disabled ? '缺少对应的立创料号' :
                    model ? '按料号获取在线 OBJ 或 STEP 模型' : '查看导出几何或按料号获取在线数据';
                tab.hidden = tab.disabled && this.localModel;
            }
            this.dialog.showModal();
            this.resize.observe(this.$('stage'));
            const tab = this.localModel || step ? 'model' : /_footprint_easyeda\.json$/i.test(path) ? 'footprint' : 'symbol';
            this.select(tab);
            this.$(tab).focus();
        }
        heading() {
            const p = this.data.drawing?.part || {};
            const name = p.name || this.item.name || this.item.id || '元件预览';
            tidy(this.$('title'),name);
            tidy(this.$('meta'),[this.item.id,p.brand || this.item.brand,p.package || this.item.package]
                .filter(x => x && x !== name).join('  ·  ') || (this.localModel ? '本地 3D 模型' : '元件预览'));
        }
        close() {
            if (!this.visible) return;
            if (this.pending || this.pickedStep) this.send('cancelPreview');
            this.step.cancel();
            this.pending = '';
            this.resize.disconnect();
            this.clearScene();
            this.data = {};
            this.tab = '';
            this.dialog.close();
            if (this.opener?.isConnected && !this.opener.disabled) this.opener.focus({preventScroll:true});
            else document.querySelector('#edaFilter')?.focus({preventScroll:true});
            this.opener = null;
        }
        clearScene() {
            this.scene?.destroy();
            this.scene = null;
            this.$('stage').querySelector('canvas')?.remove();
        }
        group() {return this.tab === 'model' ? 'model' : 'drawing';}
        select(tab) {
            if (this.tab === tab) return;
            this.tab = tab;
            for (const btn of this.tabs) {
                const active = btn.dataset.tab === tab;
                btn.tabIndex = active ? 0 : -1;
                btn.setAttribute('aria-selected',String(active));
            }
            this.$('stage').setAttribute('aria-labelledby','ev-'+tab);
            this.draw();
        }
        receive(msg) {
            if (!this.visible || !this.pending) return;
            if (this.pending === 'model' && this.format === 'step') {
                if (msg.action === 'stepChunk') return this.step.chunk(msg);
                if (msg.action === 'stepRuntime') return this.step.load(msg);
                if (msg.ok) {
                    if (this.tab === 'model') this.status(true,'正在解析 STEP 几何…');
                    return this.step.parse(msg.stepSize);
                }
            }
            if (msg.action === 'partPreview') this.complete(msg);
        }
        complete(msg) {
            if (!this.visible || !this.pending) return;
            const group = this.pending;
            this.pending = '';
            if (group === 'model' && !msg.ok) this.step.cancel();
            this.data[group] = msg;
            this.heading();
            if (group === this.group() || !this.data[this.group()]) this.draw();
            else this.button('refresh').disabled = this.$('format').disabled = false;
        }
        status(loading,reason = '') {
            const $ = this.$;
            $('status').hidden = false;
            $('status').classList.toggle('ev-loading',loading);
            $('message').textContent = loading ? '正在加载'+titles[this.tab]+'…' : '暂时无法显示'+titles[this.tab];
            $('reason').textContent = reason;
            $('retry').hidden = loading;
        }
        draw(refresh = false) {
            this.clearScene();
            const $ = this.$, group = this.group(), msg = this.data[group], model = group === 'model';
            const local = model ? this.localModel : this.localSource;
            const p = msg?.part;
            const symbol = this.tab === 'symbol';
            const source = local ? (model && this.format === 'step' ? '本地文件 · STEP' : '本地文件') :
                msg?.origin === 'export' ? '本次导出几何' : model ? '在线模型 · '+this.format.toUpperCase() : '在线元件数据';
            tidy($('origin'),source);
            this.hint = model ? '拖动旋转 · 右键平移 · 滚轮缩放 · 双击复位' :
                '拖动平移 · 滚轮缩放 · 点击'+(symbol ? '引脚' : '焊盘')+'查看详情';
            tidy($('info'),'');
            tidy($('count'),titles[this.tab]);
            const issue = (msg?.warnings || []).join(' · ');
            $('warning').hidden = !issue;
            tidy($('warning'),issue);
            $('unit').hidden = $('angles').hidden = $('labels').hidden = true;
            $('format').hidden = !model || local;
            $('format').disabled = !!this.pending;
            for (const name of ['in','out','fit']) this.button(name).disabled = true;
            this.button('refresh').disabled = !!this.pending;
            if (!msg) {
                this.status(true, this.pending && this.pending !== group ? '等待上一项加载完成' : '');
                if (!this.pending) {
                    this.pending = group;
                    this.button('refresh').disabled = $('format').disabled = true;
                    this.send('partPreview',{id:this.item.id || '',model,refresh,
                        path:local && !this.pickedStep ? this.path : '',pickedStep:this.pickedStep,
                        step:model && this.format === 'step'});
                }
                return;
            }
            if (!msg.ok) return this.status(false,msg.message || '未收到有效数据');
            const items = p?.[symbol ? 'pins' : 'pads'] || [];
            const graphics = p?.[symbol ? 'symbolGraphics' : 'footprintGraphics'];
            if (model ? !msg.mesh : (!items.length && !graphics?.length))
                return this.status(false,issue || '元件没有提供对应的几何数据');
            $('status').hidden = true;
            tidy($('count'),model ? msg.mesh.triangles.toLocaleString()+' 个三角面' :
                items.length+(symbol ? ' 个引脚' : ' 个焊盘'));
            const canvas = document.createElement('canvas');
            canvas.tabIndex = 0;
            canvas.setAttribute('aria-label',$('title').textContent+' '+titles[this.tab]);
            $('stage').append(canvas);
            const info = text => tidy($('info'),text || this.hint);
            info('');
            try {
                if (model) {
                    this.scene = new EdaModel(canvas,info);
                    this.scene.load(msg.mesh);
                    $('angles').hidden = false;
                } else {
                    this.scene = new EdaDrawing(canvas,info);
                    this.scene.load(this.tab,p);
                    $('labels').hidden = false;
                    this.scene.setLabels(this.labels);
                    if (symbol && p.units > 1) {
                        $('unit').replaceChildren();
                        for (let i=1;i<=Math.min(p.units,512);++i) $('unit').add(new Option('单元 '+i,i));
                        $('unit').hidden = false;
                    }
                }
                this.scene.resize();
                for (const name of ['in','out','fit']) this.button(name).disabled = false;
            } catch (e) {
                this.clearScene();
                this.status(false,e.message || '数据格式不受支持');
            }
        }
    };
})();
