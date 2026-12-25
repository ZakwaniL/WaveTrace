// 独立的 16 × 16 取模演示。走向来自实际打包器，演示不读写用户在编辑的字形。
(() => {
    'use strict';
    const directions = [
        '从上到下取满一列，再向右换列',
        '从左到右取满一行，再向下换行',
        '向下取 8 点后右移，行末下移 8 行',
        '向右取 8 点后下移，列末右移 8 列'
    ];

    function element(tag, className, label) {
        const el = document.createElement(tag);
        if (className) el.className = className;
        if (label) el.textContent = label;
        if (tag === 'button') el.type = 'button';
        return el;
    }

    // 用相同的 16 × 16 网格演示连续取满一行（列）和每 8 点切换的区别。
    function diagram(index) {
        const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
        svg.setAttribute('viewBox', '0 0 36 36');
        svg.setAttribute('aria-hidden', 'true');
        const path = (d, opacity, width) => {
            const mark = document.createElementNS(svg.namespaceURI, 'path');
            mark.setAttribute('d', d);
            mark.setAttribute('stroke', 'currentColor');
            mark.setAttribute('stroke-width', width);
            mark.setAttribute('opacity', opacity);
            mark.setAttribute('fill', 'none');
            mark.setAttribute('stroke-linecap', 'round');
            mark.setAttribute('stroke-linejoin', 'round');
            if (index & 1) mark.setAttribute('transform', 'matrix(0 1 1 0 0 0)');
            svg.append(mark);
        };
        path('M2 2H34V34H2Z M2 18H34 M18 2V34', .32, 1);
        const arrow = (x, y, height) => 'M' + x + ' ' + y + 'v' + height + 'm-3 -3l3 3 3 -3';
        if (index < 2) {
            path(arrow(10, 6, 24), 1, 2.2);
            path(arrow(26, 6, 24), .55, 2.2);
        } else {
            path(arrow(10, 5, 10) + (index < 2 ? arrow(10, 21, 10) : arrow(26, 5, 10)), 1, 2.2);
            path(arrow(26, 21, 10) + (index < 2 ? arrow(26, 5, 10) : arrow(10, 21, 10)), .45, 2.2);
        }
        return svg;
    }

    function picker(root, node, change) {
        root.setAttribute('role', 'group');
        root.setAttribute('aria-label', '扫描方式');
        node.items.forEach((name, i) => {
            let button = root.children[i];
            if (!button) {
                button = element('button');
                root.append(button);
            }
            if (button.textContent !== name) button.replaceChildren(diagram(i), name);
            button.title = directions[i];
            button.disabled = !!node.disabled;
            button.classList.toggle('on', node.index === i);
            button.setAttribute('aria-pressed', String(node.index === i));
            button.onclick = () => change(i);
        });
    }

    function iconButton(icon, title) {
        const button = element('button', 'icon');
        const mark = element('i');
        setIcon(mark, icon);
        button.append(mark);
        button.title = title;
        button.setAttribute('aria-label', title);
        return button;
    }

    class ScanPreview extends HTMLElement {
        connectedCallback() {
            const root = document.documentElement;
            const syncMotion = () => {
                const still = root.classList.contains('still');
                if (this.still === still) return;
                this.still = still;
                if (this.toggle) this.play(!still && !this.userPaused);
            };
            syncMotion();
            this.motion = new MutationObserver(syncMotion);
            this.motion.observe(root, {attributes:true, attributeFilter:['class']});
            this.schedule();
        }
        disconnectedCallback() {
            this.motion?.disconnect();
            clearTimeout(this.timer);
        }

        setup() {
            this.paused = this.still;
            const heading = element('div', 'scan-heading');
            const mode = element('button', 'scan-order', '序号');
            mode.title = '查看全部 32 个字节的位置与走向';
            mode.setAttribute('aria-label', mode.title);
            mode.onclick = () => {
                const show = this.dataset.view !== 'order';
                this.dataset.view = show ? 'order' : 'dots';
                mode.setAttribute('aria-pressed', String(show));
            };
            mode.setAttribute('aria-pressed', 'false');
            this.toggle = iconButton('pause', '暂停演示');
            this.toggle.onclick = () => {
                this.userPaused = !this.paused;
                this.play(!this.userPaused);
            };
            const replay = iconButton('reset', '从头演示');
            replay.onclick = () => { this.userPaused = false; this.startOver(); this.play(true); };
            heading.append(element('strong', '', '取模演示'), mode, this.toggle, replay);

            const area = element('div', 'scan-area');
            const board = element('div', 'scan-board');
            board.setAttribute('role', 'img');
            this.board = board;
            this.dots = Array.from({length: 256}, () => element('i', 'scan-dot'));
            this.groups = Array.from({length: 32}, (_, i) => {
                const group = element('div', 'scan-group');
                group.append(element('span', '', String(i + 1).padStart(2, '0')));
                return group;
            });
            board.append(...this.dots, ...this.groups);
            area.append(board);

            const meta = element('div', 'scan-meta');
            this.caption = element('strong');
            this.progress = element('span');
            meta.append(this.caption, this.progress);
            this.note = element('div', 'scan-note');
            this.bits = element('div', 'scan-bits');
            this.replaceChildren(heading, area, meta, this.bits, this.note);
            if (this.paused) mode.click();
            this.play(!this.paused);
        }

        update(node) {
            const {color, msb, inverted, order} = node.scan;
            this.hidden = color || order.length !== 256;
            if (this.hidden) {
                clearTimeout(this.timer);
                this.key = null;
                return;
            }
            if (!this.board) this.setup();
            const polarity = inverted ? '阳码 · 亮点 0' : '阴码 · 亮点 1';
            const bitOrder = msb ? 'D7 → D0' : 'D0 → D7';
            const bits = bitOrder + '    ' + polarity;
            if (this.bits.textContent !== bits) this.bits.textContent = bits;
            const label = '16 × 16 点阵，' + node.items[node.index] + '，' + directions[node.index] + '，' + bits;
            if (this.board.getAttribute('aria-label') !== label) this.board.setAttribute('aria-label', label);
            const key = node.index + '/' + msb;
            // 文本输入、手绘和切换输出格式都会刷新表单，只有走向改变才重启动画。
            if (key === this.key) return;
            this.key = key;
            // 原生 order 按 D0 到 D7 索引。高位先时，扫描首点映射到 D7，实际走向不变。
            this.order = msb ? order.map((_, i) => order[i ^ 7]) : order;
            const horizontal = !!(node.index & 1);
            this.board.dataset.axis = horizontal ? 'row' : 'column';
            this.caption.textContent = node.items[node.index] + ' · ' + (msb ? '高位在前' : '低位在前');
            this.note.textContent = directions[node.index];

            // 箭头表示点阵上的扫描路径，D7 / D0 表示首个点写入的位。
            this.groups.forEach((group, i) => {
                const pos = this.order[i * 8];
                group.style.gridColumn = (pos % 16 + 1) + ' / span ' + (horizontal ? 8 : 1);
                group.style.gridRow = (Math.floor(pos / 16) + 1) + ' / span ' + (horizontal ? 1 : 8);
                group.firstChild.textContent = String(i + 1).padStart(2, '0') + ' →';
            });
            this.startOver();
        }

        play(playing) {
            this.paused = !playing;
            this.toggle.title = playing ? '暂停演示' : '继续演示';
            this.toggle.setAttribute('aria-label', this.toggle.title);
            setIcon(this.toggle.firstChild, playing ? 'pause' : 'play');
            this.schedule();
        }

        startOver() {
            for (const cell of this.dots) cell.className = 'scan-dot';
            for (const group of this.groups) group.className = 'scan-group';
            this.step = -1;
            this.advance();
        }

        advance() {
            const i = ++this.step;
            if (i === this.order.length) return this.startOver();
            if (i > 0) this.dots[this.order[i - 1]].className = 'scan-dot done';
            this.dots[this.order[i]].className = 'scan-dot head';
            if (i % 8 === 0) {
                const index = i / 8;
                if (index) this.groups[index - 1].className = 'scan-group done';
                this.groups[index].className = 'scan-group current';
                this.progress.textContent = (index + 1) + ' / 32 B';
            }
            this.schedule();
        }

        schedule() {
            clearTimeout(this.timer);
            if (!this.isConnected || this.hidden || this.paused || !this.order) return;
            // 一圈结束后短暂停留。只更新首尾两个点，不重绘字模画布或触发 C++ 消息。
            this.timer = setTimeout(() => this.advance(), this.step === 255 ? 750 : 40);
        }
    }

    customElements.define('glyph-scan', ScanPreview);
    window.GlyphScan = {picker};
})();
