// 独立试算，仅读取终端的帧格式和预设，不向设备发送命令。
(() => {
    'use strict';
    const $ = name => document.getElementById('rate' + name);
    const text = (name, value) => { $(name).textContent = value; };
    const format = (n, digits = 3) => n.toLocaleString('en-US', n && n < 10 ** -digits ?
        {maximumSignificantDigits:3} : {maximumFractionDigits:digits});
    const emptyPacket = () => ({Tx:'', Rx:'', Wait:0, Target:''});

    // 请求与应答依次占用线路。等待是整轮中不传输字符的总时间，只加一次。
    function calculate(baud, bits, tx, rx, wait) {
        const charTime = bits * 1000 / baud;
        const time = (tx + rx) * charTime + wait;
        return {speed:baud / bits, time, hz:1000 / time, tx:tx * charTime, rx:rx * charTime};
    }

    function verdict(baud, totalBits, wait, target, presets) {
        const el = $('Verdict');
        el.hidden = !target;
        if (!target) return;
        // 总等待以 µs、目标频率以 mHz 参与比较，避免临界点因为浮点舍入多算 1 bps。
        const milliHz = Math.round(target * 1000);
        const budget = 1e9 - Math.round(wait * 1000) * milliHz;
        const minimum = budget > 0 ? Math.ceil(totalBits * milliHz * 1e6 / budget) : Infinity;
        const next = presets.find(rate => rate >= minimum);
        const status = document.createElement('b');
        status.textContent = baud >= minimum ? '满足目标' : '低于目标';
        el.classList.toggle('shortfall', baud < minimum);
        const note = budget <= 0 ? '等待已占满目标周期，请缩短等待或降低频率。' :
            minimum > BaudControl.maximum ? '所需波特率超过终端范围，请缩短报文或降低频率。' :
            '至少需要 ' + format(minimum) + ' bps' + (next ? '，可选预设 ' + next + ' bps' : '，需自定义波特率');
        el.replaceChildren(status, document.createTextNode(note));
    }

    // 仅标注帧格式规定的电平。数据位、奇偶校验位由实际报文决定。
    function drawFrame(dataBits, parity, stop, bits, baud) {
        const fields = [['起始', 0], ...Array.from({length:dataBits}, (_,i) => ['D' + i, '0/1'])];
        if (parity !== 'N') fields.push(['校验', {E:'偶', O:'奇', M:1, S:0}[parity]]);
        fields.push(['停止', 1, stop]);
        text('Frame', dataBits + parity + stop + ' · 低位先发');
        text('Timing', '每位 ' + format(1e6 / baud) + ' µs　每字符 ' + format(bits * 1e6 / baud) + ' µs');
        const wave = $('Wave');
        wave.setAttribute('aria-label', '低位先发，' + fields.map(([name,bit]) => name + ' ' + bit).join('，'));
        wave.replaceChildren(...fields.map(([name,bit,width = 1], i) => {
            const cell = document.createElement('div');
            cell.style.flexGrow = width;
            const signal = document.createElement('span');
            if (typeof bit === 'number') {
                signal.className = bit ? 'high' : 'low';
                if (!i || fields[i-1][1] === 1-bit) signal.classList.add('edge');
            }
            signal.textContent = bit;
            cell.append(name, signal);
            return cell;
        }));
        text('Formula', '1 起始 + ' + dataBits + ' 数据 + ' + Number(parity !== 'N') + ' 校验 + ' + stop +
            ' 停止 = ' + bits + ' 位 / 字符。连续传输上限 = 波特率 ÷ ' + bits + '。');
    }

    function compare(baud, bits, tx, rx, wait) {
        const rates = [...new Set([9600,115200,baud])].sort((a,b) => a-b);
        const longest = tx ? calculate(rates[0], bits, tx, rx, wait).time : 0;
        const rows = $('Rows');
        rows.replaceChildren();
        for (const rate of rates) {
            const row = rows.insertRow();
            row.classList.toggle('current', rate === baud);
            row.insertCell().textContent = rate;
            row.insertCell().textContent = format(rate / bits,2);
            if (!tx) {
                for (let i = 0; i < 3; ++i) row.insertCell().textContent = '—';
                continue;
            }
            const result = calculate(rate, bits, tx, rx, wait);
            row.insertCell().textContent = format((tx + rx) * result.hz,2);
            const timing = row.insertCell();
            const bar = document.createElement('span');
            bar.style.setProperty('--fraction', result.time / longest);
            timing.append(bar, format(result.time));
            row.insertCell().textContent = format(result.hz,2);
        }
    }

    function measure() {
        const length = $('Length'), delay = $('Delay'), width = $('Width');
        const line = !length.value && !delay.value ? '' : length.value && delay.value && length.validity.valid && delay.validity.valid ?
            '单程延迟 ' + format(length.valueAsNumber * delay.valueAsNumber / 1000, 4) + ' µs' : '请检查线长和单位延迟';
        const rate = !width.validity.valid ? '请输入 0.001 至 1,000,000 µs 的位宽' :
            width.value ? '实测约 ' + format(1e6 / width.valueAsNumber, 1) + ' bps' : '';
        text('Measured', [line,rate].filter(Boolean).join('　·　'));
    }

    window.SerialRateView = class SerialRateView {
        constructor(state) {
            this.state = state;
            this.baud = new BaudControl($('BaudField'), 'rateBaud');
            for (const key of ['Bits','Parity','Stop']) {
                const original = document.getElementById(key.toLowerCase());
                for (const option of original.options) $(key).add(option.cloneNode(true));
                $(key).onchange = () => this.update();
            }
            for (const key of ['Tx','Rx','Wait','Target']) $(key).oninput = () => this.update();
            $('Read').onclick = () => this.read(this.state());
            $('Reset').onclick = () => {
                this.setMode('round', true);
                this.read(this.state());
                for (const field of $('Wire').querySelectorAll('input')) field.value = field.defaultValue;
                measure();
            };
            $('Single').onclick = () => this.setMode('single');
            $('Round').onclick = () => this.setMode('round');
            $('Wire').oninput = measure;
        }

        open() {
            if (this.mode) return;
            this.setMode('round', true);
            this.read(this.state());
            measure();
        }

        read(s) {
            $('Bits').value = s.bits;
            $('Parity').value = s.parity;
            $('Stop').value = s.stop;
            this.baud.render(s.baud, false, () => this.update());
            this.update();
        }

        setMode(mode, reset = false) {
            if (reset) this.drafts = {round:emptyPacket(), single:emptyPacket()};
            else {
                if (this.mode === mode) return;
                for (const key of Object.keys(this.drafts[this.mode])) this.drafts[this.mode][key] = $(key).value;
            }
            this.mode = mode;
            for (const [key,value] of Object.entries(this.drafts[mode])) $(key).value = value;
            const round = mode === 'round';
            $('Reply').hidden = $('Rx').disabled = !round;
            for (const [key,on] of [['Round',round],['Single',!round]]) {
                $(key).classList.toggle('on', on);
                $(key).setAttribute('aria-pressed', String(on));
            }
            text('Help', round ? '长度含地址、帧头和校验。总等待包括换向、设备处理和帧间空闲，重叠时间只算一次。' :
                '长度含帧头、校验和行尾。连续发送时总等待填 0，有间隔时填两包之间的空闲时间。');
            if (!reset) this.update();
        }

        update() {
            const round = this.mode === 'round';
            const data = Number($('Bits').value), parity = $('Parity').value, stop = Number($('Stop').value);
            const unit = data === 8 ? 'B' : '字符';
            text('TxLabel', (round ? '请求' : '报文') + '长度 (' + unit + ')');
            text('RxLabel', '应答长度 (' + unit + ')');
            const missing = !$('Tx').value || (round && !$('Rx').value);
            const error = ($('Tx').value && !$('Tx').validity.valid) || (round && $('Rx').value && !$('Rx').validity.valid) ?
                '长度须为 1 至 1,000,000 的整数。' :
                !$('Wait').validity.valid ? '总等待范围为 0 至 3,600,000 ms，最多三位小数。' :
                !$('Target').validity.valid ? '目标范围为 0.001 至 1,000,000 Hz，最多三位小数。' :
                !data || !parity || !stop ? '请补全串口参数。' : '';
            text('Error', error);
            $('Error').hidden = !error;
            $('Results').hidden = !!error || !this.baud.input.validity.valid;
            $('Empty').hidden = !$('Results').hidden;
            if ($('Results').hidden) return;
            const baud = Number(this.baud.input.value);
            const bits = 1 + data + Number(parity !== 'N') + stop;
            const tx = missing ? 0 : $('Tx').valueAsNumber, rx = round && !missing ? $('Rx').valueAsNumber : 0;
            const wait = $('Wait').valueAsNumber, target = Number($('Target').value);
            const result = missing ? null : calculate(baud,bits,tx,rx,wait);
            text('Speed',format(baud / bits,2));
            text('Unit',unit + '/s');
            text('TimeLabel', round ? '每轮耗时' : '每包周期');
            text('HzLabel', round ? '最高轮询频率' : '最高发送频率');
            text('Time',result ? format(result.time) : '—');
            text('Hz',result ? format(result.hz,2) : '—');
            verdict(baud, (tx + rx) * bits, wait, result ? target : 0, this.baud.rates);
            drawFrame(data, parity, stop, bits, baud);
            text('Throughput','连续 (' + unit + '/s)');
            text('Average',(round ? '平均收发' : '平均发送') + ' (' + unit + '/s)');
            text('Breakdown', missing ? (round ? '请填写请求和应答长度' : '请填写报文长度') :
                (round ? '请求 ' : '发送 ') + format(result.tx) +
                (round ? ' + 应答 ' + format(result.rx) : '') + ' + 等待 ' + format(wait) + ' ms');
            compare(baud,bits,tx,rx,wait);
        }
    };
})();
