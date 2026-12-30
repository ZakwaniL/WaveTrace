(() => {
    "use strict";

    const byId = id => document.getElementById(id);
    const maxRows = 4000;
    const maxBytes = 32768;
    const directions = new Set(["RX", "TX", "ERR", "MARK", "GAP"]);
    const encoder = new TextEncoder();
    const decoders = new Map();
    const displays = {asText: "文本", asHex: "HEX", asDec: "DEC"};
    const frameActions = [
        ["inspect", "协议预览"], ["bytes", "查看字节"], ["copy", "复制"],
        ["plot", "定位波形"], ["prepare", "填入发送区"], ["mark", "添加标记"]
    ];

    function element(tag, className, text) {
        const node = document.createElement(tag);
        node.className = className;
        node.textContent = text;
        return node;
    }

    function timestamp(ms) {
        const time = new Date(ms);
        if (!Number.isFinite(time.getTime())) return "--:--:--.---";
        const two = n => String(n).padStart(2, "0");
        return two(time.getHours()) + ":" + two(time.getMinutes()) + ":" +
            two(time.getSeconds()) + "." + String(time.getMilliseconds()).padStart(3, "0");
    }

    // 设备可能发来二进制或控制字符。每个事件占一行，原始字节可在详情中查看。
    function printable(text) {
        return text.replace(/[\x00-\x1f\x7f]/g, ch => {
            if (ch === "\r") return "\\r";
            if (ch === "\n") return "\\n";
            if (ch === "\t") return "\\t";
            return "\\x" + ch.charCodeAt(0).toString(16).padStart(2, "0").toUpperCase();
        });
    }

    // 用户换编码时可以从缓存的原始字节重新解码，暂停中的历史快照也保持一致。
    function decode(item, encoding) {
        if (item.encoding === encoding) return;
        item.encoding = encoding;
        if (!item.bytes.length) return;
        if (encoding === "ASCII") {
            item.text = printable(String.fromCharCode(...item.bytes));
            return;
        }
        if (!decoders.has(encoding)) decoders.set(encoding, new TextDecoder(encoding));
        item.text = printable(decoders.get(encoding).decode(item.bytes));
    }

    function preview(event) {
        const dir = directions.has(event.dir) ? event.dir : "ERR";
        const hex = String(event.hex ?? "").slice(0, 768);
        const bytes = Uint8Array.from(hex.match(/[a-f\d]{2}/gi) || [], byte => parseInt(byte, 16));
        const text = printable(String(event.text ?? "").slice(0, 256));
        const note = printable(String(event.note ?? "").slice(0, 160));
        const stamp = timestamp(event.time);
        const size = Number.isSafeInteger(event.size) ? event.size : bytes.length;
        return {id: event.id, dir, stamp, size, text, bytes, hex, note, truncated: !!event.truncated};
    }

    window.TerminalView = class TerminalView {
        constructor(post, toast, selectFrame) {
            this.post = post;
            this.toast = toast;
            this.selectFrame = selectFrame;
            this.log = byId("log");
            this.command = byId("command");
            this.display = "文本";
            this.encoding = byId("encoding").value || "UTF-8";
            this.raw = false;
            this.timestamps = true;
            byId("timestamps").onclick = () => {
                this.showTimestamps(!this.timestamps);
                post("options", {timestamps:this.timestamps});
            };
            this.log.setAttribute("role", "listbox");
            this.log.addEventListener("click", e => this.choose(e.target.closest(".line")));
            this.log.addEventListener("dblclick", e => this.details(e.target.closest(".line")));
            this.log.addEventListener("keydown", e => this.keyDown(e));
            this.log.addEventListener("scroll", () => {
                const {scrollTop, clientHeight, scrollHeight} = this.log;
                if (clientHeight && !this.frozen && scrollHeight - scrollTop - clientHeight > 5)
                    this.setFollow(false);
            });
            byId("follow").onclick = () => this.setFollow(!!this.frozen);
            byId("search").oninput = () => this.changeOptions();
            byId("direction").onchange = () => this.changeOptions();
            byId("encoding").onchange = () => this.changeOptions({encoding: byId("encoding").value});
            byId("raw").onclick = () => this.changeOptions({raw: !this.raw});
            byId("mark").onclick = () => post("mark");
            for (const [id, display] of Object.entries(displays)) {
                byId(id).onclick = () => this.changeOptions({display});
            }
            byId("export").title = "按当前格式和筛选条件导出会话日志，包含清空预览前的记录";
            byId("export").onclick = () => post("export");
            byId("erase").title = "清空终端预览 · Shift 单击可清空会话数据";
            byId("erase").onclick = event => {
                if (event.shiftKey && !this.replay) return byId("clearAll").showModal();
                this.reset();
                toast("已清空终端预览，波形和录制不受影响");
            };
            byId("send").onclick = () => this.send();
            this.command.oninput = () => this.updateSend();
            // 浏览器默认会把粘贴内容截到 maxlength，截断的前缀仍可能是合法命令。
            this.command.onpaste = e => {
                const pasted = e.clipboardData?.getData("text/plain");
                if (!pasted) return;
                const {value, selectionStart, selectionEnd, maxLength} = this.command;
                const next = value.slice(0, selectionStart) + pasted.replace(/\r\n?|\n/g, " ") +
                    value.slice(selectionEnd);
                if (next.length > maxLength || this.payload(next).overflow) {
                    e.preventDefault();
                    this.toast("未粘贴，内容过长。单次发送含行尾最多 32 KB", true);
                }
            };
            this.command.onkeydown = e => {
                if (e.key !== "Enter" || !wtKeys.pressed(e) || e.isComposing) return;
                e.preventDefault();
                e.stopPropagation();
                if (!e.repeat) this.send();
            };
            byId("format").onchange = () => {
                const mode = byId("format").value;
                // 允许每个字节都带 0x 前缀和一个分隔符，与原生 decodeHex 的上限一致。
                this.command.maxLength = maxBytes * (mode === "hex" ? 5 : mode === "dec" ? 4 : 3);
                const hint = mode === "hex" ? "输入十六进制字节" :
                    mode === "dec" ? "输入十进制字节" : "输入要发送的内容";
                this.command.placeholder = hint + wtKeys.label("，按 Ctrl + Enter 发送");
            };
            byId("details").querySelector(".close").onclick = () => byId("details").close();
            this.setState({});
            this.reset();
            // 切换到全屏终端后重新对齐底部，不影响用户正在查看的历史帧。
            this.resize = new ResizeObserver(() => {
                if (this.log.clientHeight && this.dirty) this.render();
                else if (!this.frozen) this.bottom();
            });
            this.resize.observe(this.log);
        }

        setState(state) {
            if (typeof state.timestamps === "boolean" && state.timestamps !== this.timestamps)
                this.showTimestamps(state.timestamps);
            this.canSend = !!state.ready && !state.replay;
            this.replay = !!state.replay;
            this.command.disabled = !!state.replay;
            byId("format").disabled = !!state.replay;
            byId("ending").disabled = !!state.replay;
            this.updateSend();
            // 设备的定期状态消息不能打断输入法或覆盖正在编辑的筛选词。
            if (!this.items) return;
            const next = {};
            if (Object.values(displays).includes(state.display) && state.display !== this.display)
                next.display = state.display;
            if (["UTF-8", "ASCII", "GBK", "GB18030"].includes(state.encoding) && state.encoding !== this.encoding)
                next.encoding = state.encoding;
            if (typeof state.raw === "boolean" && state.raw !== this.raw) next.raw = state.raw;
            if (typeof state.search === "string" && document.activeElement !== byId("search") &&
                state.search !== byId("search").value) next.search = state.search;
            if (typeof state.direction === "string") {
                const dir = state.direction === "全部" ? "" : state.direction;
                if (dir !== byId("direction").value) next.direction = dir;
            }
            if (Object.keys(next).length) this.changeOptions(next, false);
        }

        showTimestamps(enabled) {
            // 保留帧时间及行节点，切换显示不改变选中帧、历史位置、检索或导出内容。
            this.timestamps = enabled;
            this.log.classList.toggle("hide-time", !enabled);
            const button = byId("timestamps");
            button.title = enabled ? "隐藏收发时间" : "显示收发时间";
            button.classList.toggle("on", enabled);
            button.setAttribute("aria-pressed",String(enabled));
        }

        updateSend() {
            byId("send").disabled = !this.canSend || !this.command.value;
        }

        payload(text) {
            const hex = byId("format").value === "hex";
            const dec = byId("format").value === "dec";
            const ending = byId("ending").selectedIndex;
            if (!text) return {error: "请先输入发送内容"};
            let length;
            if (hex) {
                const parts = text.split(/[\s,，]+/).filter(Boolean);
                if (!parts.length || parts.some(v => !/^(?:0x)?(?:[0-9a-f]{2})+$/i.test(v)))
                    return {error: "请输入完整的 HEX 字节，如 01 02"};
                length = parts.reduce((n,v)=>n+v.replace(/^0x/i,'').length/2,0);
            } else if (dec) {
                const bytes = text.split(/[\s,，]+/).filter(Boolean);
                if (!bytes.length || bytes.some(n => !/^\d+$/.test(n) || Number(n) > 255))
                    return {error: "请输入 0 到 255 的十进制字节，用空格或逗号分隔"};
                length = bytes.length;
            } else if (this.encoding === "UTF-8") {
                length = encoder.encode(text).length;
            } else {
                if (this.encoding === "ASCII" && /[^\x00-\x7F]/.test(text))
                    return {error: "输入包含 ASCII 无法表示的字符"};
                // GBK / GB18030 的实际长度和能否无损编码由 C++ 发送路径校验。
                length = text.length;
            }
            if (length + [0, 1, 1, 2][ending] > maxBytes)
                return {overflow: true, error: "包含行尾的发送内容不能超过 32 KB"};
            return {text, hex, ending, dec};
        }

        send() {
            if (!this.canSend) return this.toast("请先连接设备，回放期间不可发送", true);
            const payload = this.payload(this.command.value);
            if (payload.error) return this.toast(payload.error, true);
            this.post("send", payload);
        }

        reset() {
            this.items = [];
            this.frozen = null;
            this.selected = null;
            this.unread = 0;
            this.visible = new Map();
            if (byId("details").open) byId("details").close();
            this.followButton();
            this.render();
        }

        changeOptions(options = {}, notify = true) {
            const sourceChanged = options.raw !== undefined && options.raw !== this.raw;
            this.raw = options.raw ?? this.raw;
            this.display = options.display ?? this.display;
            this.encoding = options.encoding ?? this.encoding;
            byId("encoding").value = this.encoding;
            byId("raw").classList.toggle("on", this.raw);
            byId("raw").setAttribute("aria-pressed", String(this.raw));
            if (byId("raw").type === "checkbox") byId("raw").checked = this.raw;
            if (options.search !== undefined) byId("search").value = options.search;
            if (options.direction !== undefined) byId("direction").value = options.direction;
            for (const [id, display] of Object.entries(displays)) {
                byId(id).classList.toggle("on", display === this.display);
                byId(id).setAttribute("aria-pressed", String(display === this.display));
            }
            if (notify) this.post("options", {
                display: this.display, encoding: this.encoding, raw: this.raw,
                search: byId("search").value, direction: byId("direction").value
            });
            // 切换批次来源时不允许继续对先前显示的帧 ID 进行操作。
            if (sourceChanged) this.reset();
            else this.render();
        }

        // 暂停只冻结展示快照，后台继续收数。恢复时一次性绘制最近的有限条记录。
        setFollow(on) {
            if (on === !this.frozen) return;
            this.frozen = on ? null : this.items.slice();
            this.unread = 0;
            this.followButton();
            if (on) this.render();
        }

        followButton() {
            const button = byId("follow");
            button.classList.toggle("on", !this.frozen);
            button.setAttribute("aria-pressed", String(!this.frozen));
            button.title = this.frozen ? "恢复自动滚动" : "暂停自动滚动";
        }

        bottom() {
            this.log.scrollTop = this.log.scrollHeight;
        }

        update(events) {
            if (!events?.length) return;
            const incoming = events.slice(-maxRows).map(preview);
            this.items.push(...incoming);
            const expired = this.items.splice(0, Math.max(0, this.items.length - maxRows));
            if (this.frozen) {
                this.unread += events.length;
                this.count();
                return;
            }
            // 全屏波形和工具箱会隐藏终端。此时只缓存数据，避免每批触发不可见的 DOM 布局。
            if (!this.log.clientHeight) {
                this.dirty = true;
                return;
            }
            if (this.dirty) return this.render();
            // 只移除过期行并附加新批次，连续采样时避免每次重建整个终端。
            for (const item of expired) {
                this.visible.get(item.id)?.row.remove();
                this.visible.delete(item.id);
            }
            this.append(incoming);
        }

        render() {
            const top = this.log.scrollTop;
            this.dirty = false;
            this.visible.clear();
            this.log.replaceChildren();
            this.append(this.frozen || this.items);
            if (this.frozen) this.log.scrollTop = top;
        }

        append(items) {
            const direction = byId("direction").value;
            const query = byId("search").value.toLowerCase();
            const fragment = document.createDocumentFragment();
            for (const item of items) {
                if (direction && item.dir !== direction) continue;
                if (this.display === "文本") decode(item, this.encoding);
                const data = this.display === "DEC" ? item.bytes.join(" ") :
                    this.display === "HEX" ? item.hex : item.text;
                if (query && ![item.stamp, item.dir, data, item.note].some(s => s.toLowerCase().includes(query)))
                    continue;
                const row = element("div", "line", "");
                row.id = "frame-" + item.id;
                row.dataset.frame = String(item.id);
                row.setAttribute("role", "option");
                row.classList.toggle("selected", item.id === this.selected);
                row.setAttribute("aria-selected", String(item.id === this.selected));
                row.title = "双击查看报文详情";
                const payload = data || item.note || "—";
                row.append(element("span", "stamp", item.stamp), element("span", "dir " + item.dir, item.dir),
                    element("span", "payload", payload + (item.truncated ? " …" : "")),
                    element("span", "length", item.size + " B"));
                fragment.append(row);
                this.visible.set(item.id, {row, item});
            }
            if (this.visible.size) {
                this.log.querySelector(".log-empty")?.remove();
                this.log.append(fragment);
                if (!this.frozen) this.bottom();
            } else {
                const empty = (this.frozen || this.items).length ? "没有匹配的报文" : "等待收发数据";
                if (this.log.firstElementChild?.textContent.trim() !== empty) {
                    const message = element("div", "log-empty", empty);
                    if (!(this.frozen || this.items).length)
                        message.prepend(byId("idleSignal").content.cloneNode(true));
                    this.log.replaceChildren(message);
                }
            }
            if (!this.visible.has(this.selected)) this.log.removeAttribute("aria-activedescendant");
            this.count();
        }

        count() {
            const total = (this.frozen || this.items).length;
            const shown = this.visible.size;
            const count = shown === total ? String(total) : shown + " / " + total;
            byId("eventCount").textContent = count + (this.unread ? "  +" + this.unread : "");
            byId("eventCount").title = "预览最近 " + maxRows + " 条，每条最多 256 字节";
            byId("erase").disabled = !total && !this.unread;
            byId("export").disabled = !this.items.length;
        }

        choose(row, notify = true) {
            if (!row) return;
            this.setFollow(false);
            const previous = this.visible.get(this.selected)?.row;
            previous?.classList.remove("selected");
            previous?.setAttribute("aria-selected", "false");
            this.selected = Number(row.dataset.frame);
            row.classList.add("selected");
            row.setAttribute("aria-selected", "true");
            this.log.setAttribute("aria-activedescendant", row.id);
            if (notify) this.selectFrame(this.selected);
        }

        reveal(id) {
            const match = item => item.id === id;
            if (!this.frozen?.some(match) && !this.items.some(match)) return false;
            if (this.dirty) this.render();
            if (!this.visible.has(id)) {
                if (!this.frozen?.some(match)) {
                    this.frozen = this.items.slice();
                    this.unread = 0;
                }
                this.followButton();
                this.changeOptions({direction: "", search: ""});
            }
            const row = this.visible.get(id)?.row;
            if (!row) return false;
            this.choose(row, false);
            // 从独立波形页定位时，等工作台显示后再滚动到选中行。
            const center = () => {
                if (this.selected === id)
                    this.visible.get(id)?.row.scrollIntoView({block: "center", inline: "nearest"});
            };
            if (this.log.clientHeight) center();
            else requestAnimationFrame(center);
            return true;
        }

        keyDown(e) {
            const row = this.visible.get(this.selected)?.row;
            if (e.key === "Enter") return this.details(row);
            if (!this.visible.size || !["ArrowUp", "ArrowDown"].includes(e.key)) return;
            e.preventDefault();
            const up = e.key === "ArrowUp";
            const next = row ? (up ? row.previousElementSibling : row.nextElementSibling)
                : (up ? this.log.lastElementChild : this.log.firstElementChild);
            if (next) {
                this.choose(next);
                next.scrollIntoView({block: "nearest"});
            }
        }

        details(row) {
            if (!row) return;
            const item = this.visible.get(Number(row.dataset.frame))?.item;
            if (!item) return;
            const body = byId("detailBody");
            body.replaceChildren(element("p", "", "#" + item.id + "  ·  " + item.stamp + "  ·  " +
                item.dir + "  ·  " + item.size + " B"));
            if (item.truncated) body.append(element("p", "", "仅预览前 256 字节，帧操作使用完整报文。"));
            decode(item, this.encoding);
            for (const [label, text] of [["文本 · " + this.encoding, item.text], ["HEX", item.hex],
                ["DEC", item.bytes.join(" ")], ["解析与备注", item.note]]) {
                if (text) body.append(element("h3", "", label), element("pre", "", text));
            }
            const buttons = element("div", "frame-actions", "");
            const actions = item.truncated ? [["full", "完整报文"], ...frameActions] : frameActions;
            for (const [action, label] of actions) {
                const button = element("button", "", label);
                button.disabled = (!item.size && action !== "mark") ||
                    (action === "prepare" && this.replay);
                button.onclick = () => {
                    byId("details").close();
                    this.post("frame", {id: item.id, action});
                };
                buttons.append(button);
            }
            body.append(buttons);
            if (!byId("details").open) byId("details").showModal();
        }
    };
})();
