(() => {
    "use strict";

    const text = (el, value) => {
        const next = String(value ?? "");
        if (el.textContent !== next) el.textContent = next;
    };

    // 每次只对齐同一层的子节点。持续刷新采样和日志时，保留输入法、光标、滚动位置及画布。
    function patch(parent, render) {
        const old = new Map(Array.from(parent.children, el => [el.formKey, el]));
        let next = parent.firstElementChild;
        render((key, tag, classes = "") => {
            let el = old.get(key);
            if (el && el.localName !== tag) el = null;
            if (!el) {
                el = document.createElement(tag);
                el.formKey = key;
                if (tag === "button") el.type = "button";
            }
            if (el !== next) {
                if (el.parentNode === parent && parent.moveBefore) parent.moveBefore(el, next);
                else parent.insertBefore(el, next);
            }
            if (el.className !== classes) el.className = classes;
            next = el.nextElementSibling;
            return el;
        });
        while (next) {
            const following = next.nextElementSibling;
            next.remove();
            next = following;
        }
    }

    function setValue(input, value) {
        if (input.value === value) return;
        if (input.localName !== "textarea") {
            input.value = value;
            return;
        }
        const top = input.scrollTop;
        const left = input.scrollLeft;
        const atEnd = input.scrollHeight <= top + input.clientHeight + 3;
        input.value = value;
        // 生成的点阵代码从数组头开始阅读，不跟随日志一样跳到末行。
        const follow = input.readOnly && atEnd && !input.closest('.f-column:has(> .scan-preview)');
        input.scrollTop = follow ? input.scrollHeight : top;
        input.scrollLeft = left;
    }

    function bindText(input, node, submit, enter) {
        input.disabled = !!node.disabled;
        input.readOnly = !!node.readonly;
        input.placeholder = node.placeholder || "";
        input.maxLength = node.maxLength ?? 32767;
        input.autocomplete = "off";
        input.spellcheck = false;
        if (input.localName === "input") {
            const type = node.password ? "password" : "text";
            if (input.type !== type) input.type = type;
        }
        // 密码没有回传值。编辑期间后端的旧快照不能覆盖已输入的新内容。
        const changedPage = input.page !== node.start;
        const editing = input === document.activeElement && !input.readOnly;
        if (!node.password && (!editing || changedPage)) setValue(input, node.text || "");
        if (changedPage) input.scrollTop = 0;
        input.page = node.start;
        input.oninput = e => {
            if (!e.isComposing && !input.readOnly && !input.disabled) submit(input.value);
        };
        input.onkeydown = e => {
            if (!e.isComposing && !e.repeat && e.key === "Enter" && enter && !input.readOnly) {
                e.preventDefault();
                enter();
            }
        };
    }

    function options(select, node, change) {
        const items = node.items || [];
        const disabled = new Set(node.disabledItems || []);
        const placeholder = !node.editable && node.placeholder;
        // 发送历史或收藏里即使只有一条记录，也要允许再次选择同一命令。
        const offset = placeholder ? 1 : 0;
        // 字体下拉可能有几百项，刷新预览时不反复创建选项。
        if (!select.labelsCache || select.offset !== offset || select.labelsCache.length !== items.length ||
            items.some((v, i) => v !== select.labelsCache[i] || disabled.has(i) !== select.disabledCache.has(i))) {
            const options = document.createDocumentFragment();
            if (placeholder) {
                const hint = document.createElement("option");
                hint.disabled = true;
                options.append(hint);
            }
            items.forEach((label, index) => {
                const option = document.createElement("option");
                option.value = String(index);
                option.disabled = disabled.has(index);
                text(option, label);
                options.append(option);
            });
            select.replaceChildren(options);
            select.labelsCache = items;
            select.disabledCache = disabled;
            select.offset = offset;
        }
        select.disabled = !!node.disabled || !items.length;
        if (placeholder) text(select.firstElementChild, placeholder + (node.text ? " · " + node.text : ""));
        const index = placeholder ? 0 : node.index;
        if (select.selectedIndex !== index) select.selectedIndex = index;
        select.onchange = () => {
            const selected = select.selectedIndex - offset;
            if (placeholder) select.selectedIndex = 0;
            if (!select.disabled && selected >= 0) change(selected);
        };
    }

    function numeric(input, node, action, slider = false) {
        const type = slider ? "range" : "number";
        if (input.type !== type) input.type = type;
        input.disabled = !!node.disabled;
        input.readOnly = !!node.readonly;
        input.min = node.min;
        input.max = node.max;
        input.step = node.step || 1;
        if (slider ? !input.dragging : input !== document.activeElement)
            setValue(input, String(node.value));
        const valid = () => Number.isFinite(input.valueAsNumber) &&
            input.valueAsNumber >= node.min && input.valueAsNumber <= node.max &&
            (node.decimals > 0 || Number.isInteger(input.valueAsNumber));
        input.oninput = () => {
            if (input.readOnly || input.disabled || !valid()) return;
            input.dragging = slider;
            action("set", input.valueAsNumber);
        };
        const finish = () => {
            if (slider && input.dragging) {
                input.dragging = false;
                action("release", input.valueAsNumber);
            } else if (!slider && !valid()) {
                setValue(input, String(node.value));
            }
        };
        input.onchange = input.onblur = input.onpointercancel = finish;
    }

    function button(el, label, disabled, click) {
        text(el, label);
        el.disabled = !!disabled;
        el.onclick = click;
    }

    function pager(add, node, action) {
        const {start, pageSize, total} = node;
        if (!pageSize || total <= pageSize) return;
        const end = Math.min(start + pageSize, total);
        patch(add("pager", "div", "f-pager"), slot => {
            button(slot("previous", "button"), "上一页", node.disabled || !start,
                () => action("page", Math.max(0, start - pageSize)));
            text(slot("range", "span"), (start + 1) + " – " + end + " / " + total);
            button(slot("next", "button"), "下一页", node.disabled || end >= total,
                () => action("page", end));
        });
    }

    // 列表与表格都用绝对行号通信，翻页不会把编辑提交到上一页的同一行。
    function bindCell(el, node, row, col, data, action, describe) {
        const disabled = !!(node.disabled || data.disabled);
        const send = (op, value) => {
            if (!disabled) action(op, value, {row, col});
        };
        el.title = data.tip || "";
        el.tabIndex = disabled || data.widget || !data.readonly ? -1 : 0;
        el.setAttribute("aria-disabled", String(disabled));
        el.onclick = () => send("select");
        el.ondblclick = () => send("activate");
        el.onkeydown = e => {
            if (!e.isComposing && e.key === "Enter" && !e.repeat && !data.widget) {
                e.preventDefault();
                send("activate");
            }
        };
        patch(el, add => {
            if (data.widget) {
                describe(add, disabled ? {...data.widget, disabled: true} : data.widget, 0);
                return;
            }
            if (typeof data.checked === "boolean") {
                const check = add("check", "input", "f-toggle");
                check.type = "checkbox";
                check.disabled = disabled;
                check.checked = data.checked;
                check.onchange = () => send("cell", check.checked);
            }
            if (data.readonly) {
                text(add("text", "span"), data.text);
            } else {
                const edit = add("edit", "input", "f-cell");
                bindText(edit, {...data, disabled}, value => send("cell", value));
                if (node.commitScope) {
                    // 暂存整次编辑。轮询刷新期间应答继续使用上一次确认的值。
                    if (edit.commitScope !== node.commitScope) {
                        edit.commitScope = node.commitScope;
                        edit.dirty = false;
                        edit.onblur = null;
                        if (document.activeElement === edit) edit.blur();
                        setValue(edit, data.text);
                    }
                    edit.oninput = () => { edit.dirty = true; };
                    edit.onblur = () => {
                        const value = edit.value;
                        const commit = edit.dirty && !disabled && value !== data.text;
                        edit.dirty = false;
                        setValue(edit, data.text);
                        if (commit) action("cell", value, {row, col, commitScope:node.commitScope});
                    };
                    edit.onkeydown = e => {
                        if (e.isComposing || !["Enter","Escape"].includes(e.key)) return;
                        e.preventDefault();
                        e.stopPropagation();
                        if (e.key === "Escape") edit.dirty = false;
                        edit.blur();
                    };
                }
                edit.onfocus = () => {
                    if (node.index !== row || node.col !== col) send("select");
                };
            }
        });
    }

    function collection(el, node, action, describe) {
        patch(el, add => {
            const scroll = add("scroll", "div", node.commitScope ? "f-scroll registers" : "f-scroll");
            if (scroll.page !== node.start) scroll.scrollTop = 0;
            scroll.page = node.start;
            if (node.kind === "list") {
                const off = new Set(node.disabledItems);
                const fixed = new Set(node.readonlyItems);
                scroll.setAttribute("role", "listbox");
                patch(scroll, slot => node.items.forEach((label, i) => {
                    const row = node.start + i;
                    const selected = row === node.index;
                    const item = slot(row, "div", "f-item" + (selected ? " selected" : ""));
                    item.setAttribute("role", "option");
                    item.setAttribute("aria-selected", String(selected));
                    bindCell(item, node, row, 0, {text: label, disabled: off.has(row), widget: node.widgets?.[row],
                        readonly: fixed.has(row), checked: node.checks?.[i]}, action, describe);
                }));
            } else {
                patch(scroll, slot => patch(slot("table", "table"), table => {
                    patch(table("header", "thead"), head => patch(head("row", "tr"), cols => {
                        node.headers.forEach((label, i) => text(cols(i, "th"), label));
                    }));
                    patch(table("body", "tbody"), rows => node.rows.forEach((cells, i) => {
                        const row = node.start + i;
                        const tr = rows(row, "tr", row === node.index ? "selected" : "");
                        patch(tr, cols => cells.forEach((cell, col) => {
                            const current = row === node.index && col === node.col;
                            bindCell(cols(col, "td", current ? "current" : ""), node, row, col, cell, action, describe);
                        }));
                    }));
                }));
            }
            pager(add, node, action);
        });
    }

    const tags = {label: "span", button: "button", check: "label", input: "input",
        number: "label", slider: "input", canvas: "canvas"};

    window.FormView = class FormView {
        constructor(parentElement, emit) {
            this.parent = parentElement;
            this.emit = emit;
            this.describe = this.describe.bind(this);
        }

        clear() {
            this.parent.replaceChildren();
        }

        render(root) {
            this.scan = this.example = null;
            patch(this.parent, add => this.describe(add, root, 0));
            if (this.scan && this.example) this.example.update(this.scan);
        }

        describe(add, node, slot) {
            if (!node?.kind) return;
            const {id, kind} = node;
            const editable = kind === "select" && node.editable;
            const tag = kind === "select" ? (editable || node.scan ? "div" : "select") : tags[kind] || "div";
            let classes = editable ? "f-combo" : "f-" + kind;
            if (node.serialPort) classes += " serial-port";
            if (node.baud) classes = "baud-control";
            if (node.scan) classes = "scan-picker";
            if (typeof node.style === "string" && /^[\w-]+$/.test(node.style)) classes += " " + node.style;
            if (node.checked) classes += " on";
            if (node.vertical) classes += " vertical";
            const el = add(kind + ":" + (id ?? "slot" + slot), tag, classes);
            const action = (op, value, extra = {}) => {
                if (id && !node.disabled && this.parent.contains(el))
                    this.emit({id, op, ...(value === undefined ? {} : {value}), ...extra});
            };
            if (id) el.dataset.control = String(id);
            el.title = node.tip || "";
            el.style.gridRow = Number.isInteger(node.row) ? (node.row + 1) + " / span " + node.rowSpan : "";
            el.style.gridColumn = Number.isInteger(node.col) && Number.isInteger(node.row)
                ? (node.col + 1) + " / span " + node.colSpan : "";
            el.style.flexGrow = node.stretch || "";
            switch (kind) {
            case "label":
                text(el, node.text);
                break;
            case "button":
                button(el, node.text, node.disabled, () => action("click"));
                if (node.checkable) el.setAttribute("aria-pressed", String(node.checked));
                break;
            case "check":
                patch(el, child => {
                    const box = child("box", "input");
                    box.type = "checkbox";
                    box.disabled = !!node.disabled;
                    box.checked = node.checked;
                    box.onchange = () => action("set", box.checked);
                    text(child("label", "span"), node.text);
                });
                break;
            case "input":
                bindText(el, node, value => action("set", value), () => action("activate"));
                if (node.trackFocus) {
                    el.onfocus = () => action("focus", true);
                    el.onblur = () => action("focus", false);
                    el.onclick = el.onkeyup = e => {
                        if (!e.isComposing && el.selectionStart === el.selectionEnd)
                            action("cursor", el.selectionStart);
                    };
                    if (node.selectionStart >= 0 && el !== document.activeElement)
                        el.setSelectionRange(node.selectionStart, node.selectionEnd);
                }
                break;
            case "area":
                patch(el, child => {
                    const area = child("text", "textarea");
                    bindText(area, node, value => action("set", value, {start: node.start}));
                    pager(child, node, action);
                });
                break;
            case "number":
                patch(el, child => {
                    if (node.prefix) text(child("prefix", "span"), node.prefix);
                    numeric(child("value", "input"), node, action);
                    if (node.suffix) text(child("suffix", "span"), node.suffix);
                });
                break;
            case "slider":
                numeric(el, node, action, true);
                break;
            case "select":
                if (node.baud) {
                    el.baud ??= new BaudControl(el, "deviceBaud");
                    el.baud.render(node.text, node.disabled, value => action("set", value));
                    break;
                }
                if (node.scan) {
                    this.scan = node;
                    GlyphScan.picker(el, node, i => action("select", i));
                    break;
                }
                if (!editable) {
                    options(el, node, index => action("select", index));
                    break;
                }
                patch(el, child => {
                    const input = child("custom", "input", "f-input");
                    bindText(input, node, value => action("set", value));
                    const select = child("options", "select", "f-select");
                    options(select, node, index => {
                        setValue(input, node.items[index]);
                        action("select", index);
                    });
                    select.title = "选择预设值";
                });
                break;
            case "table":
            case "list":
                collection(el, node, action, this.describe);
                break;
            case "canvas":
                el.dataset.instrument = node.name;
                el.style.pointerEvents = node.disabled ? "none" : "";
                window.paintInstrument(el, node, event => {
                    if (!node.disabled && this.parent.contains(el)) this.emit({...event, id});
                });
                break;
            case "spacer":
                break;
            default:
                if (kind === "grid") el.style.gridTemplateColumns = "repeat(" + node.columns + ", minmax(0,1fr))";
                patch(el, child => {
                    if (kind === "tabs") {
                        const disabled = new Set(node.disabledItems);
                        patch(child("tabs", "div", "f-tabs-nav"), tab => node.items.forEach((label, i) => {
                            const item = tab(i, "button", i === node.index ? "on" : "");
                            button(item, label, node.disabled || disabled.has(i), () => action("select", i));
                            item.setAttribute("aria-pressed", String(i === node.index));
                        }));
                    }
                    if (kind === "group" && node.checkable) {
                        patch(child("title", "label", "f-check"), field => {
                            const box = field("box", "input");
                            box.type = "checkbox";
                            box.disabled = !!node.disabled;
                            box.checked = !!node.checked;
                            box.onchange = () => action("set", box.checked);
                            text(field("label", "span"), node.text);
                        });
                    } else if (kind === "group" && node.text) {
                        text(child("title", "h3"), node.text);
                    }
                    node.children?.forEach((item, i) => {
                        this.describe(child, item, i);
                        if (item.kind === "canvas" && item.name === "glyph")
                            this.example = child("scanPreview", "glyph-scan", "scan-preview");
                    });
                });
            }
        }
    };
})();
