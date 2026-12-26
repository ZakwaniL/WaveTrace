// 选中标记跟随真实控件。动画不参与导航、表单提交或设备状态更新。
(() => {
    'use strict';
    const root = document.documentElement;
    const nav = document.querySelector('nav');
    const motion = document.getElementById('motion');
    const panels = document.getElementById('panels');
    const reduced = matchMedia('(prefers-reduced-motion: reduce)');
    const active = new Set();

    function setMotion() {
        root.classList.toggle('still', !motion.checked);
        if (!motion.checked) for (const animation of active) animation.cancel();
    }
    function systemMotion() {
        motion.checked = !reduced.matches;
        setMotion();
    }
    motion.addEventListener('change', setMotion);
    reduced.addEventListener('change', systemMotion);
    systemMotion();

    // 用 offset 获取按下和悬停变换之前的坐标，兼容窄侧栏、换行页签和不同长度的标签。
    function position(group) {
        const item = group.querySelector(':scope > button:is(.chosen,.on)');
        if (!item || !item.offsetWidth) {
            group.removeAttribute('data-slide');
            return;
        }
        const {offsetLeft:x, offsetTop:y, offsetWidth:w, offsetHeight:h} = item;
        group.style.setProperty('--pick-x', x + 'px');
        group.style.setProperty('--pick-y', y + 'px');
        group.style.setProperty('--pick-w', w + 'px');
        group.style.setProperty('--pick-h', h + 'px');
        group.setAttribute('data-slide','');
    }

    const selector = 'nav, #pinList, #terminal .switch, #tcpMode, #rateMode';
    const groups = document.querySelectorAll(selector);
    const sizes = new ResizeObserver(entries => {
        for (const entry of entries) position(entry.target);
    });
    const changes = new MutationObserver(records => {
        const dirty = new Set();
        for (const record of records) {
            const target = record.target;
            if (record.type === 'childList') dirty.add(target);
            else if (target.tagName === 'BUTTON') dirty.add(target.parentElement);
        }
        for (const group of dirty) if (group && group.isConnected && group.matches(selector)) position(group);
    });
    for (const group of groups) {
        sizes.observe(group);
        changes.observe(group, {childList:true, subtree:true, attributes:true, attributeFilter:['class']});
        position(group);
    }

    let currentView;
    window.workbenchMotion = {
        select(view, selected) {
            const previous = nav.querySelector('button.chosen');
            for (const button of nav.querySelectorAll('button')) {
                button.classList.toggle('chosen', button === selected);
                if (button === selected) button.setAttribute('aria-current','page');
                else button.removeAttribute('aria-current');
            }
            const changed = currentView && (currentView !== view || previous !== selected);
            if (selected?.dataset.tool) selected.scrollIntoView({block:'nearest'});
            currentView = view;
            if (!changed || !motion.checked) return;
            const direction = previous && selected && previous.offsetTop > selected.offsetTop ? -1 : 1;
            for (const animation of active) animation.cancel();
            // 顶栏、状态栏和回放时间轴保持原位。只在显式切换页面时过渡一次。
            for (const panel of panels.children) {
                if (panel.id === 'transport' || panel.id === 'terminalBar' || panel.classList.contains('splitter') || !panel.offsetWidth) continue;
                const animation = panel.animate([
                    {transform: 'translateY(' + direction * 8 + 'px)', opacity:.72},
                    {transform: 'none', opacity:1}
                ], {duration:175, easing:'cubic-bezier(.2,.75,.3,1)'});
                active.add(animation);
                animation.oncancel = animation.onfinish = () => active.delete(animation);
            }
        }
    };
})();
