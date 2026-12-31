// 元件清单和筛选留在当前视图。仅由原生端读写文件、读取剪贴板或发起联网任务。
(() => {
    'use strict';
    const $ = id => document.getElementById('eda' + id);
    const PAGE = 50;
    const MAX = 1000;
    const formats = {
        kicad: '符号库 .kicad_sym、封装库 .pretty 与 3D 模型',
        altium: '原理图库 .SchLib 与封装库 .PcbLib',
        cadence: '生成 Capture 和 Allegro 导入文件，最终转换需安装 SPB',
        step: '仅下载 STEP 三维模型',
        obj: '仅下载 OBJ 三维模型与材质',
        source: '下载上游符号和封装的 JSON 数据'
    };
    const template = `
    <div class="bar">
        <h2><i data-icon="eda"></i>元件库</h2>
        <div class="eda-tabs" role="group" aria-label="元件库视图">
            <button id="edaCollection" aria-pressed="true">收集与导出</button>
            <button id="edaLocal" aria-pressed="false">本地库</button>
        </div>
        <div class="spacer"></div>
        <button id="edaWatch" class="quiet" role="switch" aria-checked="false" title="仅在收集页识别新复制的料号，自动查询元件资料">
            剪贴板收集<span></span>
        </button>
        <button id="edaBack" class="icon" title="返回工具箱 · Esc" aria-label="返回工具箱"><i data-icon="close"></i></button>
    </div>
    <div class="eda-layout" id="edaBody">
        <div class="eda-list">
            <div class="eda-row eda-entry" id="edaEntry">
                <textarea id="edaInput" maxlength="131072" rows="1" spellcheck="false" aria-label="立创料号、链接、清单或待检索的型号"
                    placeholder="粘贴立创料号或链接，输入型号可检索" title="Enter 添加料号，Shift + Enter 换行"></textarea>
                <button id="edaAdd" class="eda-add"><i data-icon="plus"></i>添加</button>
                <button id="edaSearch" title="联网检索元件"><i data-icon="search"></i>检索</button>
                <button id="edaImport" title="读取 EDA 导出的 BOM，支持 XLSX、CSV、TSV、JSON 或 TXT · Ctrl + O"><i data-icon="folder"></i>导入 BOM</button>
            </div>
            <div class="eda-row eda-entry" id="edaLocation" hidden>
                <button id="edaScan" class="eda-add"><i data-icon="folder"></i>选择库目录</button>
                <button id="edaOpenStep" title="直接打开本地 .step 或 .stp 文件"><i data-icon="partBox"></i>打开 STEP</button>
                <b id="edaLibraryPath" class="eda-elide">尚未选择目录</b>
                <label id="edaKeepLibrary" title="勾选后，下次进入本地库时自动扫描此目录。取消勾选仍可继续使用，离开后清空。">
                    <input type="checkbox" id="edaRememberLibrary">记住目录
                </label>
                <button class="icon" id="edaRescan" title="重新扫描" aria-label="重新扫描"><i data-icon="refresh"></i></button>
                <button id="edaFolder"><i data-icon="folder"></i>打开目录</button>
                <button id="edaMergeStart"><i data-icon="layers"></i>合并为新库</button>
            </div>
            <div class="eda-row eda-tools">
                <h3 id="edaListTitle">元件清单</h3><span class="tag" id="edaTotal">0</span>
                <div class="spacer"></div>
                <select id="edaKind" aria-label="库文件类型" hidden></select>
                <label class="find"><i data-icon="search"></i><input id="edaFilter" type="search" placeholder="筛选清单" aria-label="筛选元件" title="Ctrl + F"></label>
                <button id="edaRefresh" class="icon" title="刷新元件资料" aria-label="刷新元件资料"><i data-icon="refresh"></i></button>
                <button id="edaSave" class="quiet"><i data-icon="save"></i><span>导出清单</span></button>
                <button id="edaClear" class="icon" title="清空清单" aria-label="清空清单"><i data-icon="trash"></i></button>
            </div>
            <div class="eda-scroll" id="edaViewport">
                <table id="edaTable">
                    <thead id="edaHead"></thead>
                    <tbody id="edaRows"></tbody>
                </table>
                <div class="eda-empty" id="edaEmpty">
                    <svg width="124" height="80" viewBox="0 0 124 80" aria-hidden="true">
                        <g fill="none" stroke="currentColor" stroke-linecap="round" stroke-linejoin="round">
                            <path opacity=".3" d="M44 28H29l-9-9H10m34 17H11m33 8H23l-8 8H4m40 0h-9L22 65H12m68-37h12l9-9h12M80 36h33m-33 8h21l8 8h10m-39 0h9l13 13h10"/>
                            <g opacity=".6"><circle cx="8" cy="19" r="2"/><circle cx="9" cy="36" r="2"/><circle cx="10" cy="65" r="2"/><circle cx="115" cy="19" r="2"/><circle cx="115" cy="36" r="2"/><circle cx="114" cy="65" r="2"/></g>
                            <path stroke-width="2" d="M44 28h-6m6 8h-6m6 8h-6m6 8h-6m42 0h6m-6-8h6m-6-8h6m-6-8h6M50 22v-6m8 6v-6m8 6v-6m8 6v-6m0 42v6m-8-6v6m-8-6v6m-8-6v6"/>
                            <rect width="36" height="36" x="44" y="22" rx="5" fill="var(--chip)" stroke-width="1.7"/>
                            <circle cx="50" cy="28" r="1" fill="currentColor"/><path stroke-width="2" d="M56 40h12m-6-6v12"/>
                        </g>
                    </svg>
                    <h3 id="edaEmptyTitle"></h3><p id="edaEmptyText"></p>
                </div>
            </div>
            <div class="eda-row eda-foot">
                <span id="edaPicked"></span>
                <button id="edaRemove" class="quiet">移除所选</button>
                <span id="edaLookup" aria-live="polite" hidden></span>
                <button id="edaRetryInfo" class="quiet" hidden>重试</button>
                <div class="spacer"></div>
                <div id="edaPager" class="eda-row" hidden>
                    <button id="edaPrevious" class="icon" aria-label="上一页" title="上一页"><i data-icon="right"></i></button>
                    <span id="edaPage"></span>
                    <button id="edaNext" class="icon" aria-label="下一页" title="下一页"><i data-icon="right"></i></button>
                </div>
            </div>
        </div>
        <div class="eda-export" id="edaExport">
            <div class="eda-options">
                <h3>导出设置</h3>
                <div id="edaMode" class="eda-tabs" role="group" aria-label="写入方式">
                    <button id="edaNew" aria-pressed="true">新建库</button>
                    <button id="edaAppend" aria-pressed="false">追加到已有库</button>
                </div>
                <label id="edaFormatLabel" for="edaFormat">目标格式</label>
                <select id="edaFormat">
                    <option value="kicad">KiCad</option>
                    <option value="altium">Altium Designer</option>
                    <option value="cadence">Cadence</option>
                    <option value="step">STEP 模型</option>
                    <option value="obj">OBJ 模型</option>
                    <option value="source">源数据 JSON</option>
                </select>
                <p id="edaFormatInfo"></p>
                <div id="edaParts">
                    <div class="eda-row">
                        <label><input type="checkbox" id="edaSymbol" checked>符号</label>
                        <label><input type="checkbox" id="edaFootprint" checked>封装</label>
                        <label id="edaModelLabel"><input type="checkbox" id="edaModel" checked>3D 模型</label>
                    </div>
                    <label id="edaMergeLabel"><input type="checkbox" id="edaMerge" checked>合并为同一套库</label>
                </div>
                <div id="edaCadenceField">
                    <label for="edaCadence">Cadence 安装目录</label>
                    <button class="eda-path" id="edaCadence"><span class="eda-elide">选择目录</span><i data-icon="folder"></i></button>
                </div>
                <div id="edaNewOptions">
                    <label for="edaName">库名称</label>
                    <input id="edaName" value="WaveTrace" maxlength="64" spellcheck="false" required>
                    <div id="edaNameError" class="eda-error" role="alert" hidden></div>
                    <label for="edaOutput">输出目录</label>
                    <button class="eda-path" id="edaOutput"><span class="eda-elide">选择输出目录</span><i data-icon="folder"></i></button>
                    <p>每次导出都会新建子目录</p>
                </div>
                <div id="edaAppendOptions" hidden>
                    <label for="edaTarget">库目录</label>
                    <button class="eda-path" id="edaTarget"><span class="eda-elide">选择库目录</span><i data-icon="folder"></i></button>
                    <select id="edaLibraryChoice" aria-label="选择要追加的库" hidden></select>
                    <p id="edaTargetInfo"></p>
                </div>
                <details id="edaAdvanced">
                    <summary>更多选项<i data-icon="down"></i></summary>
                    <div class="eda-row">
                        <label for="edaParallel">并发数</label>
                        <select id="edaParallel"><option>1</option><option>2</option><option>3</option><option selected>4</option><option>5</option><option>6</option></select>
                        <label id="edaEnglishLabel"><input id="edaEnglish" type="checkbox">英文参数</label>
                    </div>
                </details>
            </div>
            <div class="eda-bottom">
                <p id="edaHint"></p>
                <button id="edaStart" class="primary"><i data-icon="save"></i><span>导出所选</span></button>
            </div>
        </div>
    </div>
    <div class="eda-feedback" id="edaFeedback" role="status" hidden>
        <div class="eda-row">
            <span id="edaStatus" class="eda-elide"></span>
            <progress id="edaProgress" hidden></progress>
            <button class="quiet" id="edaCancel" hidden>取消</button>
            <button class="quiet" id="edaRetry" hidden>选择失败项</button>
            <button class="quiet" id="edaDetails" hidden>查看详情</button>
            <button class="quiet" id="edaResult" hidden><i data-icon="folder"></i>打开结果</button>
            <button class="icon" id="edaDismiss" aria-label="关闭提示" title="关闭提示"><i data-icon="close"></i></button>
        </div>
    </div>
    <dialog id="edaDialog" aria-labelledby="edaDialogTitle">
        <div class="bar"><h2 id="edaDialogTitle"></h2><div class="spacer"></div>
            <button id="edaClose" class="icon" aria-label="关闭" title="关闭"><i data-icon="close"></i></button>
        </div>
        <div id="edaMatches"></div><pre id="edaReport"></pre>
        <div id="edaMergeInfo">
            <h3>源目录</h3>
            <p id="edaMergeRoot"></p>
            <p>只合并该目录第一层的同类库，不受列表筛选影响。<span id="edaMergeFormats">请分别选择 Altium 或 KiCad 的源目录，不要混放两种格式。</span></p>
            <p>支持 <span id="edaMergeAltium">Altium 的 .SchLib、.PcbLib，以及 </span>KiCad 的 .kicad_sym、.pretty 和 .3dshapes。下一步会选择输出位置并创建新目录，原文件保持不变。</p>
            <label for="edaMergeName">新库名称</label>
            <input id="edaMergeName" maxlength="64" required>
            <div class="eda-row"><button id="edaMergeCancel">取消</button><button class="primary" id="edaMergeConfirm">确认并选择输出位置</button></div>
        </div>
        <div id="edaConfirm">
            <p id="edaConfirmText"></p>
            <div class="eda-row"><button id="edaKeep">取消</button><button id="edaDelete">确认移除</button></div>
        </div>
    </dialog>`;

    const cell = (row, value, cls = '') => {
        const td = row.insertCell();
        td.className = cls;
        td.textContent = value || '—';
        td.title = td.textContent;
        return td;
    };
    function iconButton(icon, title, callback) {
        const node = document.createElement('button'), i = document.createElement('i');
        node.title = title;
        node.setAttribute('aria-label', title);
        node.className = 'icon';
        node.onclick = callback;
        setIcon(i, icon);
        node.append(i);
        return node;
    }
    const contains = (item, query) => !query || Object.values(item).join(' ').toLowerCase().includes(query);
    const invalidName = name => !/^[\p{L}\p{N} _.-]{1,64}$/u.test(name) ||
        /^\.|\.$|^(?:con|prn|aux|nul|com[1-9]|lpt[1-9]) *(?:\.|$)/i.test(name);
    const nameHint = '限 1–64 位字母、数字、空格和 _ . -，首尾不能有点，不能使用设备名';
    const idPattern = /^C[1-9]\d{0,9}$/;
    function part(raw) {
        const text = (key, n) => String(raw[key] || '').trim().slice(0,n);
        return {id:text('id',20).toUpperCase(),catalog:text('catalog',96),name:text('name',96),package:text('package',48),
                brand:text('brand',48),description:text('description',160)};
    }
    function pathLabel(key, path, empty) {
        const node = $(key);
        node.firstElementChild.textContent = path || empty;
        node.title = path || empty;
    }

    window.EdaStudio = class EdaStudio {
        constructor(post, screen, toast) {
            this.send = (action, data) => post('eda',{action,...data});
            this.toast = toast;
            this.parts = new Map();
            this.pending = new Set();
            this.failedInfo = new Set();
            this.resolved = new Set();
            this.watchPreferred = true;
            this.altiumAvailable = true;
            this.cadenceSourceOnly = false;
            this.append = false;
            this.targets = [];
            this.targetIndex = -1;
            this.selected = new Set();
            this.files = [];
            this.page = 0;
            this.local = this.ready = this.active = this.watch = false;
            this.job = this.output = this.cadenceRoot = this.libraryPath = '';
            $('').innerHTML = template;
            this.viewer = new EdaViewer(this.send);
            $('').querySelectorAll('[data-icon]').forEach(i => setIcon(i,i.dataset.icon));
            $('Back').onclick = () => screen('tools');
            $('Collection').onclick = () => this.view(false);
            $('Local').onclick = () => this.view(true);
            $('Watch').onclick = () => {
                this.watchPreferred = !this.watch;
                this.syncWatch(true);
                this.update();
            };
            $('Refresh').onclick = () => {
                this.resolved.clear();
                $('RetryInfo').onclick();
            };
            $('RetryInfo').onclick = () => {
                this.failedInfo.clear();
                this.fillInfo();
                this.render();
            };
            $('Import').onclick = () => this.send('import');
            $('Input').onkeydown = e => {
                if (e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
                    e.preventDefault();
                    $('Add').click();
                }
            };
            $('Input').oninput = () => {
                const box = $('Input');
                $('Add').disabled = !box.value.trim() || !!this.job;
                const query = box.value.trim();
                const multi = /[\r\n\t]|https?:\/\/|C\d+[\s,;，；]+C\d+/i.test(query);
                $('Search').disabled = !query || multi || query.length > 120 || !!this.job;
                $('Search').title = multi ? '批量料号或链接请使用添加' : '联网检索单个型号或立创料号';
            };
            $('Add').onclick = () => {
                this.parsing = $('Input').value;
                this.send('parse',{text:this.parsing});
            };
            $('Search').onclick = () => {
                const keyword = $('Input').value.trim();
                if (/[\r\n\t]/.test(keyword) || keyword.length > 120)
                    return toast('请一次检索一个型号或料号',true);
                this.busy('search');
                this.send('search',{keyword});
            };
            $('Filter').oninput = $('Kind').onchange = () => { this.page = 0; this.render(); };
            $('Save').onclick = () => {
                if (this.local) this.send('saveIndex',{indexes:this.filtered});
                else this.send('saveList',{items:this.payload().filter(p => this.selected.has(p.id))});
            };
            $('Clear').onclick = () => this.confirm([...this.parts.keys()]);
            $('Remove').onclick = () => this.confirm([...this.selected]);
            $('Previous').onclick = () => { --this.page; this.render(); };
            $('Next').onclick = () => { ++this.page; this.render(); };
            $('Scan').onclick = () => this.scan(true);
            $('RememberLibrary').onchange = () => this.send('rememberLibrary',{enabled:$('RememberLibrary').checked});
            $('Rescan').onclick = () => this.scan(false);
            $('Folder').onclick = () => this.send('openLibrary',{path:''});
            $('OpenStep').onclick = () => this.send('chooseStep');
            $('MergeStart').onclick = () => {
                $('MergeRoot').textContent = this.libraryPath;
                $('MergeName').value = $('Name').value;
                this.dialog('MergeInfo','合并为新库');
                $('MergeName').select();
            };
            $('MergeName').oninput = () => $('MergeName').setCustomValidity('');
            $('MergeConfirm').onclick = () => {
                const library = $('MergeName').value.trim();
                $('MergeName').setCustomValidity(invalidName(library) ? nameHint : '');
                if (!$('MergeName').reportValidity()) return;
                $('Dialog').close();
                this.busy('merge');
                this.send('merge',{library});
            };
            $('New').onclick = () => { this.append = false; this.update(); };
            $('Append').onclick = () => { this.append = true; this.update(); };
            $('Target').onclick = () => this.send('chooseAppend');
            $('LibraryChoice').onchange = () => {
                const index = Number($('LibraryChoice').value);
                this.targetIndex = -1;
                this.update();
                if (index >= 0) this.send('chooseAppendLibrary',{index});
            };
            $('Format').onchange = () => {
                this.append = false;
                this.update();
            };
            $('Output').onclick = () => this.send('chooseOutput');
            $('Cadence').onclick = () => this.send('chooseCadence');
            $('Export').oninput = () => { this.update(); this.saveSoon(); };
            $('Start').onclick = () => {
                if (this.append && !this.targets[this.targetIndex]) return $('Target').click();
                this.flush();
                this.busy('export');
                this.send('export',{ids:[...this.selected], ...this.settings()});
            };
            $('Close').onclick = $('MergeCancel').onclick = $('Keep').onclick = () => $('Dialog').close();
            $('Cancel').onclick = () => {
                this.canceling = true;
                $('Cancel').textContent = '停止中…';
                $('Cancel').disabled = true;
                this.send('cancel');
            };
            $('Details').onclick = () => this.dialog('Report','任务详情');
            $('Dismiss').onclick = () => { $('Feedback').hidden = true; };
            $('Result').onclick = () => this.send('openOutput');
            document.addEventListener('keydown',e => {
                if (!this.active || !wtKeys.pressed(e) || e.isComposing || e.shiftKey || e.altKey || $('Dialog').open ||
                    document.querySelector('dialog[open]')) return;
                if (e.code === 'KeyF') { $('Filter').focus(); $('Filter').select(); }
                else if (e.code === 'KeyO') $(this.local?'Scan':'Import').click();
                else return;
                e.preventDefault();
            });
            window.addEventListener('pagehide',() => this.flush());
            this.view(false);
        }

        open(quiet = false) {
            const reopenLibrary = !this.active && this.local && !this.temporary;
            this.active = true;
            this.quietOpen = quiet;
            this.awaitLibrary = reopenLibrary && quiet;
            this.send('state');
            if (reopenLibrary && !quiet) this.send('libraryView',{active:true});
            if (quiet) return;
            if (this.pendingSearch) { this.results(...this.pendingSearch); this.pendingSearch = null; }
        }

        leave() {
            if (!this.active) return;
            this.viewer.close();
            this.active = false;
            if (this.local) this.closeLibrary();
            this.flush();
            this.pauseCollection();
            if ($('Dialog').open) $('Dialog').close();
        }

        syncWatch(remember = false) {
            const enabled = this.ready && this.active && !this.local && this.watchPreferred && !this.temporary;
            if (enabled !== this.watch || remember) {
                this.watch = enabled;
                this.send('watch',{enabled,remember});
            }
        }

        pauseCollection() {
            this.syncWatch();
            if (this.pending.size) this.send('stopMetadata');
            this.pending.clear();
            clearTimeout(this.infoTimer);
            this.infoTimer = null;
        }

        fillInfo() {
            if (!this.active || this.local || !this.ready || this.temporary || this.preview || this.quietOpen) return;
            const ids = [];
            for (const id of this.parts.keys()) {
                if (this.pending.has(id) || this.resolved.has(id) || this.failedInfo.has(id)) continue;
                ids.push(id);
                this.pending.add(id);
            }
            if (ids.length) this.send('metadata',{ids});
        }

        receiveInfo(items, failedIds) {
            if (!this.active || this.local) return;
            let dirty = false;
            for (const raw of items) {
                const p = part(raw), row = this.parts.get(p.id);
                if (!row || !this.pending.delete(p.id)) continue;
                this.resolved.add(p.id);
                if (raw.productId) dirty = true;
                for (const key of ['catalog','name','brand','package','description']) {
                    if (p[key] && (!row[key] || (key === 'name' && row.name === p.id))) {
                        row[key] = p[key];
                        dirty = true;
                    }
                }
            }
            for (const id of failedIds)
                if (this.pending.delete(id) && this.parts.has(id)) this.failedInfo.add(id);
            if (dirty) this.saveSoon();
            if (!this.infoTimer) this.infoTimer = setTimeout(() => {
                this.infoTimer = null;
                if (this.active && !this.local) this.render();
            }, 80);
        }

        escape() {
            if (this.viewer.visible) { this.viewer.close(); return true; }
            if ($('Dialog').open) { $('Dialog').close(); return true; }
            if ($('Filter').value) {
                $('Filter').value = '';
                $('Filter').oninput();
                return true;
            }
            return false;
        }

        view(local) {
            const changed = this.local !== local;
            this.local = local;
            if (local) this.pauseCollection();
            else { this.syncWatch(); this.fillInfo(); }
            if ((changed || this.awaitLibrary) && this.active) {
                this.awaitLibrary = false;
                if (!local) this.closeLibrary();
                else if (!this.temporary) this.send('libraryView',{active:true});
            }
            $('Collection').setAttribute('aria-pressed',String(!local));
            $('Local').setAttribute('aria-pressed',String(local));
            $('Body').classList.toggle('eda-local',local);
            $('Local').parentElement.classList.toggle('eda-second',local);
            $('Location').hidden = $('Kind').hidden = !local;
            $('Entry').hidden = $('Export').hidden = $('Watch').hidden = $('Refresh').hidden = $('Clear').hidden = $('Remove').hidden = local;
            $('ListTitle').textContent = local ? '本地元件' : '元件清单';
            $('Filter').value = '';
            $('Filter').placeholder = local ? '筛选本地库' : '筛选清单';
            $('Head').innerHTML = local ?
                '<tr><th>名称</th><th>类型</th><th>立创料号</th><th>相对路径</th><th>大小</th><th>修改时间</th><th aria-label="操作"></th></tr>' :
                '<tr><th><input type="checkbox" id="edaAll" aria-label="全选筛选结果" title="选择全部筛选结果，包含其他页"></th><th>立创料号</th><th>产品目录</th><th>品牌</th><th>型号</th><th>封装</th><th aria-label="操作"></th></tr>';
            if (!local) $('All').onchange = () => {
                for (const id of this.filtered) {
                    if ($('All').checked) this.selected.add(id); else this.selected.delete(id);
                }
                this.render();
            };
            this.page = 0;
            this.render();
        }

        selectLibrary(msg) {
            this.targets = msg.candidates || [];
            this.targetIndex = msg.index ?? -1;
            const list = $('LibraryChoice');
            const prompt = new Option('找到 '+this.targets.length+' 套库，请选择','-1');
            prompt.disabled = true;
            list.replaceChildren(prompt);
            this.targets.forEach((entry,i) => {
                const parts = [entry.library,entry.format === 'altium' ? 'Altium' : 'KiCad'];
                if (entry.relative && entry.relative !== '.') parts.push(entry.relative);
                list.add(new Option(parts.join(' · '),String(i)));
            });
            list.value = String(this.targetIndex);
            list.title = list.selectedOptions[0]?.text || '';
            if (this.targetIndex < 0 && this.targets.length > 1) list.focus();
        }

        settings(append = this.append) {
            const target = append && this.targets[this.targetIndex];
            const base = {parallel:Number($('Parallel').value),english:$('English').checked};
            if (append) return {...base,append,appendIndex:this.targetIndex,merge:true,
                format:target?.format,library:target?.library || ''};
            return {...base,append,format:$('Format').value,library:$('Name').value.trim(),
                symbol:$('Symbol').checked,footprint:$('Footprint').checked,
                model:$('Model').checked,merge:$('Merge').checked};
        }

        payload() {
            const items = [...this.parts.values()];
            if (JSON.stringify(items).length < 500000) return items;
            return items.map(item => ({...item,description:'',name:item.name.slice(0,60)}));
        }

        saveSoon() {
            if (!this.ready) return;
            clearTimeout(this.saveTimer);
            this.saveTimer = setTimeout(() => this.flush(),200);
        }

        flush() {
            if (!this.saveTimer) return;
            clearTimeout(this.saveTimer);
            this.saveTimer = null;
            // An existing library must be selected explicitly in each new session.
            const settings = this.settings(false);
            this.send('save',{settings,items:this.payload()});
        }

        add(items, source) {
            let added = 0, repeated = 0, overflow = 0;
            for (const raw of items) {
                const p = part(raw), {id} = p;
                if (!idPattern.test(id)) continue;
                const old = this.parts.get(id);
                if (old) {
                    for (const field of ['catalog','name','brand','description','package'])
                        if (p[field]) old[field] = p[field];
                    ++repeated;
                } else {
                    if (this.parts.size >= MAX) { ++overflow; continue; }
                    this.parts.set(id,p);
                    ++added;
                }
                this.selected.add(id);
            }
            this.fillInfo();
            if (!this.local && added) {
                $('Filter').value = '';
                this.page = Math.floor((this.parts.size-1)/PAGE);
            }
            this.render();
            this.saveSoon();
            if (overflow) this.toast('清单上限 1000 项，未添加 ' + overflow + ' 项',true);
            else if (repeated && source !== 'clipboard')
                this.toast('新增 ' + added + ' 项，已去重 ' + repeated + ' 项');
            return added+repeated;
        }

        confirm(ids) {
            if (!ids.length) return;
            $('ConfirmText').textContent = '将从元件清单中移除 ' + ids.length + ' 项，已导出的文件不受影响。';
            $('Delete').onclick = () => {
                $('Dialog').close();
                for (const id of ids) this.remove(id);
                this.render();
                this.saveSoon();
            };
            this.dialog('Confirm','移除元件');
            $('Keep').focus();
        }

        remove(id) {
            this.parts.delete(id);
            this.selected.delete(id);
            this.pending.delete(id);
            this.failedInfo.delete(id);
            this.resolved.delete(id);
            if (!this.parts.size) this.send('stopMetadata');
        }

        productLink(id) {
            const link = document.createElement('button');
            link.className = 'quiet eda-sku';
            link.textContent = id;
            link.title = '在浏览器中打开立创商城 '+id+' 商品页';
            link.onclick = () => this.send('openProduct',{id});
            return link;
        }

        productCell(row,id) {
            if (idPattern.test(id)) row.insertCell().append(this.productLink(id));
            else cell(row,id);
        }

        collectionRow(row,id) {
            const p = this.parts.get(id);
            const box = document.createElement('input');
            box.type = 'checkbox';
            box.checked = this.selected.has(id);
            box.setAttribute('aria-label','选择 '+id);
            box.onchange = () => {
                if (box.checked) this.selected.add(id); else this.selected.delete(id);
                this.update();
            };
            row.insertCell().append(box);
            this.productCell(row,id);
            cell(row,p.catalog);
            cell(row,p.brand);
            const loading = this.pending.has(id);
            const title = cell(row,p.name || (loading ? '查询中…' : this.failedInfo.has(id) ? '未查到资料' : '—'));
            title.title = [p.name,p.description].filter(Boolean).join('\n') || title.textContent;
            if (!p.name) title.classList.add('eda-muted');
            cell(row,p.package);
            row.insertCell().append(this.previewButton(p),iconButton('close','移除 '+id,() => {
                this.remove(id);
                this.render();
                this.saveSoon();
            }));
        }

        previewButton(p, path = '') {
            const localModel = /\.(obj|step|stp)$/i.test(path);
            const localSource = /_(symbol|footprint)_easyeda\.json$/i.test(path);
            const name = p.id || p.name;
            const title = localModel ? '查看本地 3D 模型' : localSource ? '查看本地元件源文件' :
                path ? '按料号预览元件' : '预览原理图、封装和 3D 模型';
            const button = iconButton('partEye',title + ' · ' + name,() => {
                if (this.job) return;
                const step = !path && !this.append && $('Format').value === 'step';
                this.viewer.open(p,localModel || localSource ? path : '',button,{step});
            });
            button.classList.add('eda-preview');
            button.disabled = !!this.job;
            return button;
        }

        fileRow(row, index) {
            const p = this.files[index];
            cell(row,p.name);
            cell(row,p.kind,'eda-id');
            this.productCell(row,p.id);
            cell(row,p.path);
            const size = Number(p.size) || 0;
            cell(row,size < 1024 ? size+' B' : size < 1048576 ? Math.ceil(size/1024)+' KB' : (size/1048576).toFixed(1)+' MB');
            cell(row,p.modified);
            const actions = row.insertCell();
            if (idPattern.test(p.id) || /(?:\.(?:obj|step|stp)|_(?:footprint|symbol)_easyeda\.json)$/i.test(p.path))
                actions.append(this.previewButton(p,p.path));
            if (/\.(?:kicad_sym|kicad_mod)$/i.test(p.path) ||
                (this.altiumAvailable && /\.(?:schlib|pcblib)$/i.test(p.path))) {
                const inspect = iconButton('layers','查看元件',() => {
                    this.busy('inspect');
                    this.send('inspect',{path:p.path});
                });
                inspect.classList.add('eda-inspect');
                actions.append(inspect);
            }
            actions.append(iconButton('folder','打开所在目录',() => this.send('openLibrary',{path:p.path})));
        }

        render() {
            const q = $('Filter').value.trim().toLowerCase(), kind = $('Kind').value;
            this.filtered = this.local
                ? this.files.map((item,i) => i).filter(i => (!kind || this.files[i].kind === kind) && contains(this.files[i],q))
                : [...this.parts.keys()].filter(id => contains(this.parts.get(id),q));
            const shown = this.filtered.length, total = this.local ? this.files.length : this.parts.size;
            const pages = Math.max(1,Math.ceil(shown / PAGE));
            this.page = Math.max(0,Math.min(pages-1,this.page));
            $('Previous').disabled = this.page === 0;
            $('Next').disabled = this.page+1 >= pages;
            $('Pager').hidden = pages < 2;
            $('Page').textContent = (this.page+1)+' / '+pages;
            $('Total').textContent = shown === total ? total : shown+' / '+total;
            $('Rows').replaceChildren();
            const scroll = $('Viewport');
            if (this.lastPage !== this.page || this.lastFilter !== q) scroll.scrollTop = 0;
            this.lastPage = this.page;
            this.lastFilter = q;
            for (const key of this.filtered.slice(this.page*PAGE,(this.page+1)*PAGE)) {
                const row = $('Rows').insertRow();
                if (this.local) this.fileRow(row,key); else this.collectionRow(row,key);
            }
            $('Table').hidden = !shown;
            $('Empty').hidden = !!shown;
            if (!shown) {
                $('EmptyTitle').textContent = total ? '没有匹配的元件' : this.local ?
                    this.scanned ? '目录中没有可识别的库' : '浏览本地元件库' : '添加第一批元件';
                $('EmptyText').textContent = total ? '换一个关键词或清除筛选条件' : this.local ?
                    (this.altiumAvailable ? '选择 KiCad、Altium 或 Cadence 库目录进行扫描' : '选择本地库目录进行扫描，支持查看 KiCad 元件') :
                    '复制立创料号，或导入 EDA 导出的 BOM';
            }
            this.update();
        }

        update() {
            const busy = !!this.job, selected = this.selected.size;
            if (!this.altiumAvailable && $('Format').value === 'altium') $('Format').value = 'kicad';
            const {format,symbol,footprint,model,library,append} = this.settings();
            const ad = format === 'altium', cadence = format === 'cadence';
            const eda = ad || cadence || format === 'kicad';
            $('FormatLabel').hidden = $('Format').hidden = $('FormatInfo').hidden = append;
            $('Parts').hidden = append || !eda;
            $('ModelLabel').hidden = ad && !footprint;
            $('MergeLabel').hidden = !ad || append;
            $('Mode').classList.toggle('eda-second',append);
            $('New').setAttribute('aria-pressed',String(!append));
            $('Append').setAttribute('aria-pressed',String(append));
            $('NewOptions').hidden = append;
            $('AppendOptions').hidden = !append;
            const target = this.targets[this.targetIndex];
            const multiple = this.targets.length > 1;
            $('LibraryChoice').hidden = !multiple;
            pathLabel('Target',target?.path,'选择库目录');
            const content = target && [target.symbol && '符号',target.footprint && '封装',target.model && '3D 模型'];
            $('TargetInfo').textContent = target ?
                [ad ? 'Altium Designer' : 'KiCad',target.library,content.filter(Boolean).join('、')].join(' · ') :
                multiple ? '选择要追加的整套库' :
                this.altiumAvailable ? '自动识别目录中的 KiCad 或 Altium 库' : '自动识别目录中的 KiCad 库';
            $('CadenceField').hidden = !cadence || this.cadenceSourceOnly;
            $('EnglishLabel').hidden = !eda || cadence;
            $('FormatInfo').textContent = cadence && this.cadenceSourceOnly ?
                '生成 Capture 和 Allegro 导入文件，需在 Windows 中使用 SPB 导入' : formats[format];
            $('Watch').setAttribute('aria-checked',String(this.watch));
            $('Watch').disabled = !this.ready || !!this.temporary;
            $('Refresh').disabled = !this.parts.size || !!this.pending.size || !!this.temporary;
            $('Lookup').hidden = this.local || (!this.pending.size && !this.failedInfo.size);
            $('Lookup').textContent = this.pending.size ? '查询资料中 · '+this.pending.size :
                this.failedInfo.size+' 项未查到资料';
            $('RetryInfo').hidden = this.local || !this.failedInfo.size || !!this.pending.size;
            pathLabel('Output',this.output,'导出时选择目录');
            pathLabel('Cadence',this.cadenceRoot,'可选，指定 SPB 目录');
            $('LibraryPath').textContent = $('LibraryPath').title = this.libraryPath || '尚未选择目录';
            $('RememberLibrary').disabled = !this.ready || !!this.temporary;
            $('Folder').disabled = !this.libraryPath;
            $('OpenStep').disabled = busy || !!this.temporary;
            $('Rescan').disabled = busy || !this.libraryPath;
            $('MergeStart').disabled = busy || !this.scanned || !this.files.length ||
                (!this.altiumAvailable && !this.canMergeKiCad);
            $('MergeStart').title = this.altiumAvailable ? '将同一目录下的同类库合并为新库' :
                '仅支持合并同一目录下的 KiCad 库，请勿混放 Altium 库';
            for (const inspect of $('Rows').querySelectorAll('.eda-inspect,.eda-preview')) inspect.disabled = busy;
            for (const key of ['Scan','Import','Output','Cadence','Format','Name','Target','LibraryChoice','New','Append',
                              'Symbol','Footprint','Model','Merge','Parallel','English'])
                $(key).disabled = busy;
            $('Input').oninput();
            const invalid = !append && invalidName(library);
            $('Name').setCustomValidity(invalid ? nameHint : '');
            $('NameError').hidden = !invalid;
            $('NameError').textContent = invalid ? nameHint : '';
            const missingPart = !append && eda && !(symbol || footprint || (!ad && model));
            $('Hint').textContent = missingPart ? '请至少选择一种导出内容' :
                append ? (target ? '直接更新原库，保留文件名和位置' : '选择后可核对库名和识别结果') :
                cadence && this.cadenceSourceOnly && (symbol || footprint) ? '仅生成导入文件' :
                cadence && !this.cadenceRoot && (symbol || footprint) ? '无 SPB 时保留导入文件' :
                '导出后请核对引脚、封装与模型';
            $('Start').disabled = busy || !selected || invalid || missingPart || (append && multiple && !target);
            $('Start').lastElementChild.textContent =
                this.job === 'export' ? '正在处理' : append && !target ? (multiple ? '请选择库' : '选择库目录') :
                (append ? '追加所选' : '导出所选')+(selected?' · '+selected:'');
            const icon = 'save';
            if ($('Start').firstElementChild.dataset.icon !== icon) setIcon($('Start').firstElementChild,icon);
            $('Clear').disabled = !this.parts.size;
            $('Remove').disabled = !selected;
            $('Save').lastElementChild.textContent = this.local ? '导出索引' : '导出清单';
            $('Save').title = this.local ? '将当前筛选结果保存为 CSV 或 JSON' : '将勾选的元件另存为 CSV、JSON 或 TXT';
            $('Save').disabled = busy || (this.local ? !this.filtered.length : !selected);
            if (this.local) $('Picked').textContent = '共 '+this.filtered.length+' 条记录';
            else {
                $('Picked').textContent = '已选 '+selected+' / '+this.parts.size+' 项';
                const picked = this.filtered.reduce((n,id) => n+Number(this.selected.has(id)),0);
                $('All').indeterminate = picked > 0 && picked < this.filtered.length;
                $('All').checked = picked > 0 && picked === this.filtered.length;
            }
        }

        resetLibrary() {
            this.libraryPath = '';
            this.files = [];
            this.scanned = this.resumeScan = false;
            $('Kind').replaceChildren(new Option('全部类型',''));
            if (this.local) {
                if ($('Dialog').open && (!$('MergeInfo').hidden || !$('Matches').hidden)) $('Dialog').close();
                this.page = 0;
                $('Filter').value = '';
                this.render();
            }
        }

        closeLibrary() {
            if (!this.temporary) this.send('libraryView',{active:false});
            this.resetLibrary();
        }

        scan(choose) {
            this.resumeScan = false;
            this.busy('scan');
            this.send('scan',{choose});
        }

        dialog(id, title) {
            for (const key of ['Matches','Report','Confirm','MergeInfo']) $(key).hidden = key !== id;
            $('DialogTitle').textContent = title;
            if (!$('Dialog').open) $('Dialog').showModal();
        }

        results(items, inspect = false, total = items.length) {
            $('Matches').replaceChildren();
            for (const raw of items) {
                const p = part(raw);
                const selectable = idPattern.test(p.id);
                if (!selectable && !inspect) continue;
                const line = document.createElement('div'), text = document.createElement('span');
                const name = document.createElement('b'), desc = document.createElement('small');
                if (selectable) name.append(this.productLink(p.id));
                const summary = [!selectable && p.id,p.name,p.package].filter(Boolean).join(' · ');
                if (summary) name.append((selectable ? ' · ' : '')+summary);
                desc.textContent = [p.brand,p.description].filter(Boolean).join(' · ');
                text.append(name,desc);
                const button = document.createElement('button');
                button.textContent = this.parts.has(p.id) ? '补充资料' : '添加';
                button.onclick = () => {
                    if (this.add([p],'search')) {
                        button.textContent = '已添加';
                        button.disabled = true;
                    }
                };
                line.className = 'eda-row';
                line.append(text);
                if (selectable) line.append(button);
                $('Matches').append(line);
            }
            const n = $('Matches').childElementCount;
            this.dialog('Matches',(inspect?'库内元件':'检索结果')+' · '+n+(total>n?' / '+total:''));
        }

        feedback(message, error = false, details = '', path = '') {
            const active = !!this.job;
            $('Feedback').hidden = !message;
            $('Feedback').classList.toggle('eda-error',error);
            $('Status').textContent = $('Status').title = message;
            $('Progress').hidden = !active;
            $('Cancel').hidden = !['search','export','inspect','merge'].includes(this.job);
            $('Dismiss').hidden = active;
            $('Result').hidden = !path;
            $('Result').title = path;
            $('Details').hidden = !(details || error);
            $('Report').textContent = [message,path,details].filter(Boolean).join('\n\n');
            $('Retry').hidden = true;
        }

        busy(job) {
            const previewChange = job === 'partPreview' || (!job && this.job === 'partPreview');
            if (job !== this.job) {
                this.canceling = false;
                $('Cancel').textContent = '取消';
                $('Cancel').disabled = false;
            }
            this.job = job;
            this.update();
            if (previewChange) return;
            if (!job) {
                if (!$('Progress').hidden) this.feedback('');
                if (this.resumeScan) setTimeout(() => {
                    if (this.resumeScan && !this.job) this.scan(false);
                },0);
                return;
            }
            $('Progress').removeAttribute('value');
            this.feedback(({export:'正在生成元件库…',search:'正在检索元件…',scan:'正在扫描本地库…',
                chooseAppend:'正在识别库目录…',inspect:'正在读取库内元件…',merge:'正在合并元件库…'})[job] || '正在处理…');
        }

        receive(msg) {
            const {action, items = [], message = ''} = msg;
            if (['partPreview','stepChunk','stepRuntime'].includes(action)) return this.viewer.receive(msg);
            if (action === 'metadata') return this.receiveInfo(items, msg.failedIds || []);
            if (action === 'busy') return this.busy(msg.busy ? msg.job || 'busy' : '');
            if (action === 'progress') {
                if (this.canceling || !this.job) return;
                this.feedback(message || '正在处理…');
                if (msg.committing) $('Cancel').hidden = true;
                if (msg.total > 0) {
                    $('Progress').max = msg.total;
                    $('Progress').value = msg.done || 0;
                }
                return;
            }
            if (['search','scan','export','inspect','merge'].includes(action)) this.busy('');
            if (action === 'scan' && (!this.active || !this.local)) return;
            if (action === 'inspect' && (!this.active || !this.local || !this.libraryPath)) return;
            if (msg.canceled) return;
            if (action === 'export' || action === 'merge') {
                const notes = [...new Set([...(msg.errors || []),...(msg.warnings || []),
                    msg.backup && '原库备份位置 '+msg.backup].filter(Boolean))].join('\n');
                const result = typeof msg.success === 'number'
                    ? '成功 '+msg.success+' 项 · 失败 '+(msg.failed || 0)+' 项'+(msg.files?' · '+msg.files+' 个文件':'') : '';
                const note = msg.appended ? message : result && msg.ok ? result + (notes ? ' · 有提示，请查看详情' : '') :
                    message || result || '导出未完成';
                this.feedback(note,!msg.ok,[note !== message && message,notes].filter(Boolean).join('\n'),msg.path);
                if (msg.failedIds?.length) {
                    $('Retry').hidden = false;
                    $('Retry').onclick = () => {
                        const ids = msg.failedIds.filter(id => this.parts.has(id));
                        if (!ids.length) return this.toast('当前清单中没有这些料号');
                        this.selected = new Set(ids);
                        this.view(false);
                    };
                }
                return;
            }
            if (msg.ok === false) {
                if (action === 'watch') { this.watch = !!msg.watch; this.update(); }
                if (this.job || $('Dialog').open) this.toast(message || '操作未完成',true);
                else this.feedback(message || '操作未完成',true);
                return;
            }
            switch (action) {
            case 'state':
                this.altiumAvailable = msg.altiumAvailable !== false;
                this.cadenceSourceOnly = msg.cadenceSourceOnly === true;
                $('Format').querySelector('[value="altium"]').disabled = !this.altiumAvailable;
                $('Format').querySelector('[value="altium"]').textContent =
                    this.altiumAvailable ? 'Altium Designer' : 'Altium Designer（仅 Windows）';
                $('MergeAltium').hidden = !this.altiumAvailable;
                $('MergeFormats').textContent = this.altiumAvailable ? '请分别选择 Altium 或 KiCad 的源目录，不要混放两种格式。' :
                    '请选择 KiCad 源目录，不要混放 Altium 库。';
                if (!this.ready || msg.preview) {
                    this.preview = !!msg.preview;
                    this.add(items,'state');
                    const prefs = msg.settings || {};
                    if (Object.hasOwn(formats,prefs.format)) $('Format').value = prefs.format;
                    if (prefs.parallel >= 1 && prefs.parallel <= 6) $('Parallel').value = prefs.parallel;
                    if (typeof prefs.library === 'string') $('Name').value = prefs.library.slice(0,64);
                    for (const key of ['Symbol','Footprint','Model','Merge','English']) {
                        const value = prefs[key.toLowerCase()];
                        if (typeof value === 'boolean') $(key).checked = value;
                    }
                    this.ready = true;
                }
                this.output = msg.output || '';
                this.cadenceRoot = msg.cadenceRoot || '';
                $('RememberLibrary').checked = !!msg.rememberLibrary;
                this.temporary = !!msg.temporary;
                this.watchPreferred = msg.watchPreferred ?? this.watchPreferred;
                this.watch = !!msg.watch;
                // 通过命令行定位页面时，只加载本机设置，不启用剪贴板或联网补全。
                if (!this.quietOpen) {
                    this.syncWatch();
                    this.fillInfo();
                }
                this.quietOpen = false;
                if (msg.busy && !this.job) this.busy(msg.job || 'busy');
                if (!this.local) this.render();
                break;
            case 'libraryView':
                if (!this.active || !this.local) return;
                $('RememberLibrary').checked = !!msg.rememberLibrary;
                if (!msg.rememberLibrary || !msg.libraryPath) {
                    this.resetLibrary();
                } else {
                    // 恢复时等本次扫描确认仍有可用库文件再显示目录。
                    if (this.job) this.resumeScan = true;
                    else this.scan(false);
                }
                break;
            case 'rememberLibrary':
                $('RememberLibrary').checked = !!msg.rememberLibrary;
                break;
            case 'libraryReset':
                this.resetLibrary();
                break;
            case 'chooseStep':
                if (this.active && this.local)
                    this.viewer.open({name:msg.name},msg.name,$('OpenStep'),{pickedStep:true});
                return;
            case 'chooseAppend':
            case 'chooseAppendLibrary':
                this.selectLibrary(msg);
                break;
            case 'watch':
                this.watch = !!msg.watch;
                if (this.watch && (!this.active || this.local)) this.syncWatch();
                break;
            case 'chooseOutput': this.output = msg.output; break;
            case 'chooseCadence': this.cadenceRoot = msg.cadenceRoot; break;
            case 'import':
            case 'clipboard':
            case 'parse':
                if (action==='clipboard' && (!this.watch || !this.active || this.local)) return;
                if (!this.add(items,action)) {
                    if (action !== 'clipboard' && !items.length) this.toast(message || '未识别立创料号，请检查输入或按型号检索',true);
                } else if (action === 'parse' && this.parsing === $('Input').value) {
                    $('Input').value = '';
                    $('Input').focus();
                }
                if (action==='import' && message) this.toast(message);
                break;
            case 'inspect':
            case 'search':
                if (!items.length) this.feedback(message || '没有找到匹配的元件');
                else if (this.active) this.results(items,action==='inspect',msg.total);
                else this.pendingSearch = [items,action==='inspect',msg.total];
                break;
            case 'scan':
                this.files = items;
                this.canMergeKiCad = items.some(p => /^[^/\\]+\.(?:kicad_sym|kicad_mod|pretty[/\\][^/\\]+\.kicad_mod)$/i.test(p.path)) &&
                    !items.some(p => /^[^/\\]+\.(?:schlib|pcblib)$/i.test(p.path));
                this.libraryPath = msg.libraryPath || '';
                this.scanned = true;
                $('Kind').replaceChildren(new Option('全部类型',''));
                for (const kind of new Set(items.map(p => p.kind).filter(Boolean))) $('Kind').add(new Option(kind,kind));
                this.page = 0;
                $('Filter').value = '';
                this.render();
                if (message) this.toast(message);
                break;
            case 'saveList':
            case 'saveIndex': this.toast(message || '已保存'); break;
            }
            this.update();
        }
    };
})();
