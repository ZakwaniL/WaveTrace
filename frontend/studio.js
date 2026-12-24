// 页面只负责排版和交互。工具表单与回放条共享当前窗口的会话和权限。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const groups = [
        ['本机配置', 'folder'], ['高级发送', 'send'], ['协议调试', 'layers'], ['信号分析', 'spectrum'],
        ['录制与回放', 'history'], ['开发工具箱', 'toolbox'], ['自动化测试', 'test'], ['连接设置', 'plug']
    ];
    const tools = {
        protocolTools: [
            ['协议编辑器', 'layers', 2, 0, '文本模板 · JustFloat · 二进制'],
            ['校验计算', 'test', 2, 1, 'CRC 参数 · LRC · 帧尾校验'],
            ['Modbus 调试', 'plug', 2, 2, 'RTU · ASCII · TCP · 轮询']
        ],
        signalTools: [
            ['实时波形', 'pulse', 3, 0, '双游标 · 触发 · 运算 · 对比'],
            ['三轴姿态', 'axis', 3, 1, 'IMU 字段映射 · 单位与滤波'],
            ['仪表盘', 'grid', 3, 2, '通道绑定 · 报警 · 控制'],
            ['频谱分析', 'spectrum', 3, 3, 'FFT · 窗函数 · 频率峰值'],
            ['录制与回放', 'history', 4, 0, 'WTR · CSV · BIN · 事件标记'],
            ['自动化测试', 'test', 6, 0, '步骤编排 · 自动应答 · 产测']
        ],
        hardwareTools: [
            ['字节与位', 'terminal', 5, 0, '进制 · 大小端 · 浮点 · 位域'],
            ['硬件计算', 'bolt', 5, 1, 'PWM · UART · ADC · 分压 · RGB565'],
            ['点阵字库', 'grid', 5, 2, '文字 · 图片取模 · 手绘 · 字库'],
            ['固件文件', 'folder', 5, 3, '转换 · 合并 · 差异 · ELF / MAP'],
            ['烧录与调试', 'chip', 5, 4, 'STM32 · ST-LINK · RTT / SWO'],
            ['总线分析', 'pulse', 5, 5, 'I²C · SPI · CAN / DBC 解码']
        ]
    };
    const shortcuts = [
        ['新建会话', 'Ctrl N'], ['打开配置或录制', 'Ctrl O'], ['连接或断开', 'F5'],
        ['开始或停止录制', 'Ctrl R'], ['高级发送', 'Ctrl J'], ['搜索工具或报文', 'Ctrl F'],
        ['查看帮助', 'F1'], ['连接设置', 'Ctrl B'], ['清空数据', 'Ctrl Shift L'], ['终端 / 波形 / 姿态 / 取模', 'Alt 1 – 4'], ['返回', 'Esc']
    ];

    window.Studio = class Studio {
        constructor(post, screen) {
            this.post = post;
            this.screen = screen;
            this.page = -1;
            this.backTo = 'desk';
            const emit = obj => post('form', {epoch: this.epoch, ...obj});
            this.form = new FormView($('formContent'), emit);
            $('formContent').addEventListener('input', () => {
                if (this.page === 7) this.updateConnection();
            });
            this.transport = new FormView($('transport'), emit);
            this.modal = new FormView($('sheetBody'), emit);
            $('back').onclick = () => screen(this.backTo);
            $('openDevice').onclick = () => post('openDevice');
            $('linkLog').onclick = () => post('options', {split: !this.split});
            $('dismiss').onclick = () => post('dismiss', {epoch: this.epoch});
            $('sheet').oncancel = e => {
                e.preventDefault();
                if (!$('dismiss').hidden) $('dismiss').click();
            };
            $('guide').querySelector('.close').onclick = () => $('guide').close();
            $('help').onclick = () => $('guide').showModal();
            for (const [name, keys] of shortcuts) {
                const label = document.createElement('span'), key = document.createElement('kbd');
                label.textContent = name;
                key.textContent = keys;
                $('shortcuts').append(label, key);
            }
            this.catalog();
        }

        catalog() {
            for (const [id, entries] of Object.entries(tools)) {
                for (const [label, icon, group, tab, description] of entries) {
                    const b = document.createElement('button');
                    const glyph = document.createElement('i'), arrow = document.createElement('i');
                    const body = document.createElement('span'), info = document.createElement('small');
                    setIcon(glyph, icon);
                    setIcon(arrow, 'right');
                    info.textContent = description;
                    body.append(label, info);
                    b.append(glyph, body, arrow);
                    b.dataset.page = group;
                    b.dataset.tab = tab;
                    b.title = label + ' · ' + description;
                    // 关键字精确命中子工具时直接打开，例如 ADC 或 DBC。
                    b.onclick = () => {
                        this.keyword = search.value.trim().normalize('NFKC').toLowerCase();
                        this.post('page', {group, tab});
                    };
                    $(id).append(b);
                }
            }
            const normalize = value => value.normalize('NFKC').toLowerCase().replace(/\s+/g, '');
            const search = $('toolSearch');
            search.oninput = () => {
                const query = normalize(search.value);
                let count = 0;
                for (const id of Object.keys(tools)) {
                    const buttons = Array.from($(id).children);
                    for (const b of buttons) {
                        b.hidden = !normalize(b.title).includes(query);
                        if (!b.hidden) ++count;
                    }
                    $(id).parentElement.hidden = buttons.every(b => b.hidden);
                }
                $('toolCount').textContent = count + ' 项';
                $('noTools').hidden = count > 0;
                $('catalog').scrollTop = 0;
            };
            search.onkeydown = e => {
                if (e.isComposing) return;
                if (e.key === 'Enter') $('catalog').querySelector('button:not([hidden])')?.click();
                if (e.key === 'Escape' && search.value) {
                    e.stopPropagation();
                    search.value = '';
                    search.oninput();
                }
            };
            search.oninput();
        }

        // 和串口快捷弹窗共用后台参数，所有网络与总线配置在同一处选择。
        devices(body) {
            const source = body.children.find(c => c.kind === 'select');
            if (!source) return;
            const icons = ['plug', 'net', 'net', 'send', 'layers', 'chip', 'terminal', 'radio'];
            const list = $('deviceTypes');
            if (!list.children.length) {
                for (const [i, label] of source.items.entries()) {
                    const button = document.createElement('button'), icon = document.createElement('i');
                    setIcon(icon, icons[i]);
                    button.append(icon, label);
                    list.append(button);
                }
            }
            for (const [idx, button] of Array.from(list.children).entries()) {
                button.classList.toggle('on', idx === source.index);
                button.setAttribute('aria-pressed', String(idx === source.index));
                button.disabled = !!source.disabled;
                button.onclick = () => this.post('form', {
                    epoch: this.epoch, id: source.id, op: 'select', value: idx
                });
            }
        }

        calculators(body) {
            const find = node => node.kind === 'tabs' ? node : node.children?.map(find).find(Boolean);
            const tabs = find(body);
            if (!tabs) return;
            const values = [];
            const read = node => {
                if (node.kind === 'number') values.push(node.value);
                node.children?.forEach(read);
            };
            read(tabs);
            window.paintCalculator($('calculatorView'), tabs.index, values);
        }

        state(s) {
            this.split = s.split;
            $('linkLog').classList.toggle('on', s.split);
            $('linkLog').setAttribute('aria-pressed', String(s.split));
            $('openDevice').textContent = s.active ? '断开连接' : '连接设备';
            this.replay = s.replay;
            this.active = s.active;
            this.updateConnection();
            this.layout();
        }

        updateConnection() {
            const serial = $('formContent').querySelector('.serial-port input');
            const invalid = serial && (!serial.value.trim() || $('formContent').querySelector('.baud-control input:invalid'));
            $('openDevice').disabled = this.replay || (!this.active && !!invalid);
        }

        layout() {
            const linked = this.page === 1 || (this.page === 3 && this.split);
            $('panels').classList.toggle('linked', !!linked);
            $('panels').dataset.group = this.page;
        }

        render(msg) {
            this.epoch = msg.epoch;
            const sheet = $('sheet');
            if (msg.modal) {
                $('sheetTitle').textContent = msg.title;
                $('dismiss').hidden = msg.locked;
                this.modal.render(msg.body);
                if (!sheet.open) {
                    document.querySelectorAll('dialog[open]').forEach(d => d.close());
                    sheet.showModal();
                    sheet.querySelector('input:not([disabled]),textarea')?.focus();
                }
                return;
            }
            if (sheet.open) {
                sheet.close();
                this.modal.clear();
            }
            $('transport').hidden = !msg.transport;
            if (msg.transport) this.transport.render(msg.transport);
            else this.transport.clear();

            // 离开实时仪表时，途中仍可能收到上一轮刷新。
            if (this.leaving && msg.page >= 0) return;
            const changed = this.page !== msg.page || this.tab !== msg.tab;
            this.page = msg.page;
            this.tab = msg.tab;
            this.layout();
            if (msg.page < 0) {
                this.leaving = false;
                if (changed) this.form.clear();
                return;
            }
            if (changed || $('panels').dataset.screen !== 'studio') {
                const previous = $('panels').dataset.screen;
                if (previous !== 'studio') this.backTo = previous;
                this.screen('studio', false);
                const [title, icon] = groups[msg.page];
                $('studioName').textContent = title;
                setIcon($('studioIcon'), icon);
                $('studio').dataset.page = msg.page;
                $('studio').dataset.tab = msg.tab;
                $('studioTabs').replaceChildren();
                msg.tabs.forEach((label, tab) => {
                    const button = document.createElement('button');
                    button.textContent = label;
                    button.classList.toggle('on', tab === msg.tab);
                    button.setAttribute('aria-pressed', String(tab === msg.tab));
                    button.onclick = () => this.post('page', {group: msg.page, tab});
                    $('studioTabs').append(button);
                });
                $('deviceActions').hidden = msg.page !== 7;
                $('linkLog').hidden = msg.page !== 3;
                $('allTools').hidden = msg.page !== 5;
                const navPage = msg.page === 1 ? 'terminal' : msg.page === 5 ? 'tools' : '';
                document.querySelectorAll('nav button').forEach(b => {
                    b.classList.toggle('chosen', Number(b.dataset.page) === msg.page || b.dataset.screen === navPage);
                });
                $('studioScroll').scrollTop = 0;
            }
            this.form.render(msg.body);
            if (this.keyword) {
                const tabs = Array.from($('formContent').querySelectorAll('.f-tabs-nav button'));
                const match = tabs.find(b => b.textContent.normalize('NFKC').toLowerCase().includes(this.keyword));
                this.keyword = '';
                if (match && !match.classList.contains('on')) match.click();
            }
            $('deviceTypes').hidden = this.page !== 7;
            if (this.page === 7) {
                this.devices(msg.body);
                this.updateConnection();
            }
            const calculator = this.page === 5 && this.tab === 1;
            $('calculatorView').hidden = !calculator;
            if (calculator) this.calculators(msg.body);
        }
    };
})();
