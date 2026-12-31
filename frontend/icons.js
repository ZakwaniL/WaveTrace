// 统一 24px 线性图标。路径全部来自应用自身，设备数据只进入文本节点。
(() => {
    'use strict';
    const paths = {
        http: 'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M3 12h18M12 3c-5 5-5 13 0 18 5-5 5-13 0-18Z',
        bookmark: 'M6 4a1 1 0 0 1 1-1h10a1 1 0 0 1 1 1v17l-6-4-6 4z',
        eda: 'M8 6h8v12H8z M5 8h3m-3 4h3m-3 4h3m8-8h3m-3 4h3m-3 4h3 M2 5V3h4m12 0h4v2M2 19v2h4m12 0h4v-2 M11 9h2',
        speed: 'M4 18a10 10 0 1 1 16 0H4Z M12 14l5-6 M5 12h1 M8 7l.6 1 M12 5v1 M18 12h1 M13 14a1 1 0 1 1-2 0 1 1 0 0 1 2 0',
        help: 'M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0 M9 9a3 3 0 1 1 4 3c-1 .5-1 1-1 2m0 3v.2',
        plus: 'M12 4v16M4 12h16',
        share: 'M21 5a3 3 0 1 1-6 0 3 3 0 0 1 6 0 M9 12a3 3 0 1 1-6 0 3 3 0 0 1 6 0 M21 19a3 3 0 1 1-6 0 3 3 0 0 1 6 0 M8.6 10.5l6.8-4 M8.6 13.5l6.8 4',
        railFold: 'M12 5l-7 7 7 7 M20 5l-7 7 7 7',
        pin: 'm15 3 6 6-2 2-2-1-5 6v3l-7-7h3l6-5-1-2z M9 15l-6 6',
        splitView: 'M3 4h18v16H3z M3 14h18 M13 4v10',
        shield: 'M12 2 4 5v6c0 6 5 9 8 11 3-2 8-5 8-11V5z M8 12l3 3 5-6',
        clock: 'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0 M12 6v6l4 2',
        calendar: 'M5 5h14a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V7a2 2 0 0 1 2-2z M7 3v4 M17 3v4 M3 10h18 M8 14h1 M12 14h1 M16 14h1 M8 17h1 M12 17h1',
        channels: 'M3 6h3l2 4 3-8 3 8 2-4h5 M3 17h4l2 4 3-8 3 8 2-4h4',
        binary: 'M3 5h5v6H3z M13 11V5l-2 1 M20 11V5l-2 1 M16 15h5v5h-5z M6 20v-5l-2 1 M12 20v-5l-2 1',
        dots: 'M3 3h4v4H3z M10 3h4v4h-4z M17 3h4v4h-4z M3 10h4v4H3z M10 10h4v4h-4z M17 10h4v4h-4z M3 17h4v4H3z M10 17h4v4h-4z M17 17h4v4h-4z',
        can: 'M2 8h20M2 16h20 M7 5v6M17 13v6 M7 16v4M17 8V4',
        usb: 'M12 18V2m-3 3 3-3 3 3 M12 16l-6-5V8 M12 13l6-4V6 M5 7h2v2H5z M17 5h2v2h-2z M14 20a2 2 0 1 1-4 0 2 2 0 0 1 4 0',
        bus: 'M2 6h20M2 12h20M2 18h20 M7 4v4 M16 10v4 M11 16v4',
        elf: 'M14 2H5v20h14V7l-5-5v5h5 M8 18v-3m4 3v-7m4 7v-5',
        rateChart: 'M3 3v17h18 M6 15l5-6 4 3 6-7 M16 5h5v5',
        station: 'M5 3h14v8H5z M8 7h2 M12 11v6 M3 17h18 M6 17v4 M18 17v4',
        uartCalc: 'M3 8h18l-4-4 M21 16H3l4 4',
        adc: 'M2 19h5v-5h5V9h5V4h5 M2 12l8-8',
        resistor: 'M2 12h3l2-6 3 12 4-12 3 12 2-6h3',
        traceLog: 'M3 4h18v16H3z M6 9l3 3-3 3m6 0h5 M12 9h5',
        broker: 'M3 3h18v6H3z M7 6h.5 M3 12h18v6H3z M7 15h.5 M12 18v3m-4 0h8',
        palette: 'M3 5h18v14H3z M3 9h18M10 9v10 M15 9v10',
        net: 'M4 3h16v7H4z M4 14h16v7H4z M7 6.5h2 M7 17.5h2',
        bluetooth: 'm5 6 13 11-6 5V2l6 5L5 18',
        tcp: 'M3 7h17l-4-4m4 4-4 4M21 17H4l4-4m-4 4 4 4',
        udp: 'M4 3h16a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2ZM3 6l9 7 9-7',
        copy: 'M9 9h12v12H9zM5 15H3V3h12v2',
        reply: 'M10 5 3 12l7 7v-4c5 0 8 1 11 4 0-7-4-10-11-10z',
        timer: 'M9 2h6M12 2v3m6 2 2-2M12 13l3-4M20 13a8 8 0 1 1-16 0 8 8 0 0 1 16 0',
        radio: 'M9 5a9 9 0 0 0 0 14M15 5a9 9 0 0 1 0 14M10 9a4 4 0 0 0 0 6M14 9a4 4 0 0 1 0 6 M12 12v.1',
        sun: 'M17 12a5 5 0 1 1-10 0 5 5 0 1 1 10 0 M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.5 1.5m11 11L19 19M5 19l1.5-1.5m11-11L19 5',
        moon: 'M21 14A9 9 0 0 1 10 3a9 9 0 1 0 11 11Z',
        flag: 'M5 21V4c5-5 9 4 15 0v10c-6 4-10-5-15 0',
        spectrum: 'M3 10v4M7 6v12M12 2v20M17 8v8M21 5v14',
        grid: 'M3 3h7v7H3z M14 3h7v7h-7z M3 14h7v7H3z M14 14h7v7h-7z',
        terminal: 'M4 4h16a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2 M6 9l3 3-3 3 M12 15h5',
        pulse: 'M2 12h4l3-9 5 18 3-9h5',
        axis: 'M12 2v12m-9 5 9-5 9 5 M9 5l3-3 3 3 M3 15v4l4 .7 M21 15v4l-4 .7',
        folder: 'M2 6a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2z M2 10h20',
        plug: 'M8 3v6m8-6v6M5 9h14M6 9v3a6 6 0 0 0 12 0V9M12 18v4',
        stop: 'M6 6h12v12H6z',
        record: 'M20 12a8 8 0 1 1-16 0 8 8 0 0 1 16 0 M15 12a3 3 0 1 1-6 0 3 3 0 0 1 6 0',
        down: 'M6 9l6 6 6-6', right:'M9 6l6 6-6 6',
        toolbox: 'M4 7h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V9a2 2 0 0 1 2-2 M8 7V4h8v3 M2 12h20M7 11v3m10-3v3',
        layers: 'M2 7l10-5 10 5-10 5z M2 12l10 5 10-5 M2 17l10 5 10-5',
        history: 'M3 4v6h6 M3.5 10a9 9 0 1 1 2 8 M12 7v5l4 2',
        test: 'M9 3h6v4H9z M6 5H5a2 2 0 0 0-2 2v12a2 2 0 0 0 2 2h14a2 2 0 0 0 2-2V7a2 2 0 0 0-2-2h-1 M8 14l3 3 5-6',
        layout: 'M3 4h18v16H3z M3 9h18 M9 9v11',
        pause: 'M8 5v14M16 5v14', play: 'M6 4l13 8-13 8z',
        ruler: 'M3 15 15 3l6 6L9 21z M6 12l3 3m0-6 2 2m1-5 3 3',
        minus: 'M5 12h14',
        expand: 'M9 4H4v5m11-5h5v5M4 15v5h5m11-5v5h-5',
        collapse: 'M4 9h5V4m11 5h-5V4M4 15h5v5m11-5h-5v5',
        tune: 'M3 7h4m4 0h10M3 17h10m4 0h4 M7 5h4v4H7z M13 15h4v4h-4z',
        reset: 'M4 9a9 9 0 1 1 .5 7M4 3v6h6',
        orbit: 'M15 3a9 9 0 0 1 6 10 M9 21a9 9 0 0 1-6-10 M18 6C23 2 25 8 15 15S-2 21 5 13 M13 12a1 1 0 1 1-2 0 1 1 0 1 1 2 0',
        search: 'M17 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0 M15 15l6 6',
        follow: 'M12 3v13m-5-5 5 5 5-5M4 20h16',
        ota: 'M3 15v4a2 2 0 0 0 2 2h14a2 2 0 0 0 2-2v-4 M12 16V3m-5 5 5-5 5 5',
        rtos: 'M3 4v16h18M7 7h6M15 7h5M10 12h8M6 16h3m5 0h7',
        relay: 'M3 7h18l-4-4m4 14H3l4 4M3 7v4m18 6v-4',
        bandwidth: 'M3 20h18M5 16v-4m5 4V7m5 9v-6m5 6V3',
        netdiag: 'M2 12h4l3-7 5 14 3-7h5M4 4h2m12 16h2',
        codec: 'M7 6l-5 6 5 6m10-12 5 6-5 6M14 3l-4 18',
        regex: 'M4 17h3v3H4zM15 3v14M9 6l12 8M9 14l12-8',
        save: 'M12 3v11m-5-5 5 5 5-5 M3 15v4a2 2 0 0 0 2 2h14a2 2 0 0 0 2-2v-4',
        trash: 'M3 6h18M9 6V3h6v3 M5 6l1 15h12l1-15M10 10v7m4-7v7',
        send: 'M3 3l19 9L3 21l3-9z M6 12h15', close:'M5 5l14 14M5 19 19 5',
        refresh: 'M20 4v6h-6m6-1a9 9 0 0 0-16-2 M4 20v-6h6m-6 1a9 9 0 0 0 16 2',
        bolt: 'M14 2 4 14h7l-1 8 10-12h-7z',
        partEye: 'M2 12s3.5-7 10-7 10 7 10 7-3.5 7-10 7S2 12 2 12z M15 12a3 3 0 1 1-6 0 3 3 0 0 1 6 0',
        partFit: 'M3 9V4h5m8 0h5v5m0 6v5h-5M8 20H3v-5M8 9h8v6H8z',
        partBox: 'M12 2 3 7v10l9 5 9-5V7zM3 7l9 5 9-5M12 12v10',
        partSymbol: 'M7 4h10v16H7zM3 8h4m-4 8h4m10-8h4m-4 8h4M10 9v6l4-3z',
        chip: 'M5 5h14v14H5z M9 9h6v6H9z M9 2v3m6-3v3M9 19v3m6-3v3M2 9h3m-3 6h3m14-6h3m-3 6h3'
    };
    window.setIcon = (node, name) => {
        const ns = 'http://www.w3.org/2000/svg';
        const svg = document.createElementNS(ns, 'svg');
        svg.setAttribute('viewBox', '0 0 24 24');
        svg.setAttribute('aria-hidden', 'true');
        const path = document.createElementNS(ns, 'path');
        path.setAttribute('d', paths[name]);
        svg.append(path);
        node.dataset.icon = name;
        node.replaceChildren(svg);
    };
    document.querySelectorAll('[data-icon]').forEach(node => setIcon(node, node.dataset.icon));
})();
