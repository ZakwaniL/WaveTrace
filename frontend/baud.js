// 串口设置和速率试算共用同一控件。范围和预设来自 C++ 握手，输入框始终可直接编辑。
(() => {
    'use strict';
    let rates = [], min, max;
    const shortcuts = [9600, 115200, 460800, 921600];

    window.BaudControl = class BaudControl {
        static get maximum() { return max; }

        static configure(state) {
            rates = state.baudRates;
            min = state.baudMin;
            max = state.baudMax;
        }

        constructor(root, id) {
            this.root = root;
            const field = document.createElement('div');
            field.className = 'baud-field';
            const input = this.input = document.createElement('input');
            input.id = id;
            input.type = 'text';
            input.inputMode = 'numeric';
            input.autocomplete = 'off';
            input.spellcheck = false;
            input.placeholder = '输入速率';
            input.title = '可输入自定义波特率';
            input.setAttribute('aria-label', '波特率，单位 bps');
            const unit = document.createElement('span');
            unit.textContent = 'bps';
            const dropdown = document.createElement('span');
            dropdown.className = 'baud-dropdown';
            const select = this.select = document.createElement('select');
            select.title = '选择预设波特率';
            select.setAttribute('aria-label', select.title);
            const icon = document.createElement('i');
            setIcon(icon, 'down');
            dropdown.append(icon, select);
            field.append(input, unit, dropdown);

            const choices = this.choices = document.createElement('div');
            choices.className = 'baud-choices';
            const error = this.error = document.createElement('span');
            error.className = 'baud-error';
            error.id = id + 'Error';
            error.setAttribute('role', 'status');
            input.setAttribute('aria-describedby', error.id);
            root.replaceChildren(field, choices, error);

            select.onchange = () => this.choose(select.value);
            input.oninput = e => { if (!e.isComposing) this.edit(false); };
            input.onchange = () => this.edit(true);
            input.onkeydown = e => {
                if (e.key === 'Enter' && !e.isComposing) {
                    e.preventDefault();
                    this.edit(true);
                    if (input.validity.valid) input.blur();
                }
            };
        }

        render(value, disabled, change) {
            this.change = change;
            if (this.rates !== rates) {
                this.rates = rates;
                this.select.replaceChildren(...rates.map(rate => new Option(rate + ' bps', String(rate))));
                this.choices.replaceChildren();
                for (const rate of shortcuts.filter(x => rates.includes(x))) {
                    const button = document.createElement('button');
                    button.type = 'button';
                    button.textContent = rate;
                    button.onclick = () => this.choose(String(rate));
                    this.choices.append(button);
                }
            }
            this.input.disabled = this.select.disabled = !!disabled;
            for (const button of this.choices.children) button.disabled = !!disabled;
            if (this.input !== document.activeElement) this.input.value = value || '';
            this.validate();
        }

        validate() {
            const raw = this.input.value.trim();
            const rate = Number(raw);
            const ok = /^\d+$/.test(raw) && rate >= min && rate <= max;
            const message = ok ? '' : '请输入 ' + min + ' 至 ' + max + ' 之间的整数';
            this.input.setCustomValidity(message);
            this.input.setAttribute('aria-invalid', String(!ok));
            this.error.hidden = ok;
            this.error.textContent = message;
            this.select.value = ok ? String(rate) : '';
            for (const button of this.choices.children) {
                const chosen = ok && Number(button.textContent) === rate;
                button.classList.toggle('on', chosen);
                button.setAttribute('aria-pressed', String(chosen));
            }
            return ok;
        }

        choose(value) {
            this.input.value = value;
            this.edit(true);
        }

        edit(commit) {
            const valid = this.validate();
            if (valid && commit) this.input.value = String(Number(this.input.value));
            this.change(this.input.value, valid, commit);
        }
    };
})();
