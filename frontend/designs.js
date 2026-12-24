// 外观切换只更新布局和图表色板，不替换画布，也不重启采集。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const presets = [
        ['mist', '晴空', '浅色'],
        ['night', '深海', '深色']
    ];

    window.Designs = class Designs {
        constructor(post, scope, attitude) {
            this.scope = scope;
            this.attitude = attitude;
            const trigger = $('theme'), menu = $('designMenu');
            trigger.setAttribute('aria-controls', menu.id);
            const show = open => {
                menu.hidden = !open;
                trigger.setAttribute('aria-expanded', String(open));
            };
            trigger.onclick = event => {
                show(menu.hidden);
                if (!menu.hidden && event.detail === 0)
                    menu.querySelector('[aria-pressed="true"]')?.focus();
            };
            for (const [id, name, detail] of presets) {
                const button = document.createElement('button');
                button.dataset.choice = id;
                const preview = document.createElement('span');
                preview.className = 'miniature';
                preview.setAttribute('aria-hidden', 'true');
                for (let n = 0; n < 4; n++) preview.append(document.createElement('b'));
                const title = document.createElement('strong'), hint = document.createElement('small');
                title.textContent = name;
                hint.textContent = detail;
                button.append(preview, title, hint);
                button.onclick = () => {
                    this.apply(id);
                    post('options', {design: id});
                    show(false);
                    trigger.focus();
                };
                $('designOptions').append(button);
            }
            document.addEventListener('pointerdown', event => {
                if (!event.target.closest('.designs')) show(false);
            });
            document.addEventListener('keydown', event => {
                if (!menu.hidden && event.key === 'Escape') {
                    event.preventDefault();
                    show(false);
                    trigger.focus();
                }
            });
            trigger.parentElement.onfocusout = e => {
                if (e.relatedTarget && !trigger.parentElement.contains(e.relatedTarget)) show(false);
            };
        }

        apply(id) {
            if (!presets.some(item => item[0] === id)) id = 'mist';
            const root = document.documentElement;
            root.dataset.design = id;
            root.classList.toggle('light', id === 'mist');
            for (const item of $('designOptions').children)
                item.setAttribute('aria-pressed', String(item.dataset.choice === id));
            this.scope.applyTheme();
            this.attitude.applyTheme();
        }
    };
})();
