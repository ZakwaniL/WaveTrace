// 右手系 Z-Y-X 旋转，四元数按 [w, x, y, z] 排列。姿态与相机独立，拖动不改变读数。
(() => {
    'use strict';

    const DEG = Math.PI / 180;
    const clamp = (n, lo, hi) => Math.max(lo, Math.min(hi, n));
    const wrap = degrees => {
        const d = degrees % 360;
        return d > 180 ? d - 360 : d < -180 ? d + 360 : d;
    };
    const names = [
        ['ax', 'accx', 'accelx', 'accelerationx'],
        ['ay', 'accy', 'accely', 'accelerationy'],
        ['az', 'accz', 'accelz', 'accelerationz'],
        ['gx', 'gyrox', 'gyroscopex', 'wx', 'omegax'],
        ['gy', 'gyroy', 'gyroscopey', 'wy', 'omegay'],
        ['gz', 'gyroz', 'gyroscopez', 'wz', 'omegaz']
    ];
    // X 红、Y 绿、Z 蓝。读数和箭头明暗分开，保持轴标与画布之间的对比度。
    function axisTheme() {
        const {dark, red, green, blue, grid, dim, bg} = window.chartPalette();
        return {
            ring: grid, reference: dim, label: bg,
            axes: [
                { ink:red, line:dark ? red : '#e2494c', lit:'#ff999e', shade:'#ab3339' },
                { ink:green, line:dark ? green : '#10925a', lit:'#7be3a4', shade:'#087648' },
                { ink:blue, line:dark ? blue : '#197ce1', lit:'#84c5ff', shade:'#0659b0' }
            ]
        };
    }

    function product([w, x, y, z], [a, b, c, d]) {
        return [
            w * a - x * b - y * c - z * d,
            w * b + x * a + y * d - z * c,
            w * c - x * d + y * a + z * b,
            w * d + x * c - y * b + z * a
        ];
    }

    function unit(q) {
        const norm = Math.hypot(...q);
        return q.map(v => v / norm);
    }

    function rotation(roll, pitch, yaw) {
        const [x, y, z] = [roll, pitch, yaw].map(value => value * DEG / 2);
        const rx = [Math.cos(x), Math.sin(x), 0, 0];
        const ry = [Math.cos(y), 0, Math.sin(y), 0];
        const rz = [Math.cos(z), 0, 0, Math.sin(z)];
        return product(product(rz, ry), rx);
    }

    // 旋转矩阵的三列正是相机坐标系中的 X、Y、Z 单位向量。
    function basis([w, x, y, z]) {
        return [
            [1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y)],
            [2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x)],
            [2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)]
        ];
    }

    // 固定坐标系只投影一次，沿用复位视角的轴向，独立于当前姿态、归零和相机操作。
    const homeAzimuth = -135, homeTilt = 55;
    const fixedBasis = basis(product(rotation(-homeTilt, 0, 0), rotation(0, 0, homeAzimuth)));

    function angles(quaternion) {
        const [x, y, z] = basis(quaternion);
        const h = Math.hypot(x[0], x[1]);
        return {
            roll: h < 1e-6 ? 0 : Math.atan2(y[2], z[2]) / DEG,
            pitch: Math.atan2(-x[2], h) / DEG,
            yaw: (h < 1e-6 ? Math.atan2(-y[0], y[1]) : Math.atan2(x[1], x[0])) / DEG
        };
    }

    class Orientation {
        constructor() {
            this.configure({});
        }

        configure({ mapping = [], mps = false, radians = false, blend = .04 }) {
            this.mapping = mapping.slice(0, 6);
            this.mps = mps;
            this.radians = radians;
            this.blend = Number.isFinite(blend) ? clamp(blend, .005, .5) : .04;
            this.clear();
        }

        clear() {
            this.raw = [1, 0, 0, 0];
            this.reference = null;
            this.imu = false;
            this.last = null;
            this.lastGyro = null;
            this.mode = '等待数据';
        }

        get shown() {
            return this.reference ? product(this.reference, this.raw) : this.raw;
        }

        zero() {
            const [w, x, y, z] = this.raw;
            this.reference = this.reference || this.last === null ? null : [w, -x, -y, -z];
        }

        feed({time, values}) {
            if (!Number.isFinite(time) || !values) return false;
            const v = Object.create(null);
            for (const [key, value] of Object.entries(values)) {
                if (Number.isFinite(value)) v[key.toLowerCase().replace(/[_. -]/g, '')] = value;
            }

            const commit = (mode, raw, imu = false) => {
                this.mode = mode;
                this.raw = raw;
                this.imu = imu;
                this.last = time;
                if (!imu) this.lastGyro = null;
                return true;
            };
            if (!this.mapping.some(Boolean)) {
                const q = [v.qw, v.qx, v.qy, v.qz];
                const norm = Math.hypot(...q);
                if (Number.isFinite(norm) && norm > 1e-12)
                    return commit('四元数', q.map(n => n / norm));
                const euler = [v.roll ?? v.rolldeg, v.pitch ?? v.pitchdeg, v.yaw ?? v.yawdeg];
                if (euler.every(Number.isFinite))
                    return commit('欧拉角', rotation(...euler.map(wrap)));
            }

            const [x, y, z, gx, gy, gz] = names.map((aliases, i) => {
                if (this.mapping[i]) {
                    const field = values[this.mapping[i]];
                    return Number.isFinite(field) ? field : NaN;
                }
                return v[aliases.find(name => name in v)];
            });
            const magnitude = Math.hypot(x, y, z);
            const g = magnitude / (this.mps ? 9.80665 : 1);
            const gravity = g >= .2 && g <= 8;
            const gyro = [gx, gy, gz].every(Number.isFinite);
            if (!gravity && !gyro) return false;

            // 与原生端一致，机体角速度右乘增量，超过 500 ms 的断流不积分。
            let pose = this.imu ? this.raw : [1, 0, 0, 0];
            // 加速度和角速度可分别到达，只有角速度帧推进积分时钟。
            const dt = this.lastGyro === null ? NaN : (time - this.lastGyro) * .001;
            const recentGyro = dt >= 0 && dt <= .5;
            if (gyro && recentGyro && dt > 0) {
                const speed = Math.hypot(gx, gy, gz);
                if (speed > 0 && Number.isFinite(speed)) {
                    const half = speed * dt * (this.radians ? .5 : DEG / 2);
                    const s = Math.sin(half);
                    pose = unit(product(pose, [Math.cos(half), gx / speed * s, gy / speed * s, gz / speed * s]));
                }
            }
            if (gravity && (!this.imu || (!gyro && this.lastGyro === null))) {
                // 重力不能确定偏航。竖直时忽略横滚，避免微小扰动或负零翻转姿态。
                const yz = Math.hypot(y, z);
                pose = rotation(yz < magnitude * 1e-6 ? 0 : Math.atan2(y, z) / DEG, Math.atan2(-x, yz) / DEG, 0);
            } else if (gravity) {
                // 世界系重力方向与 +Z 的夹角决定倾斜修正，不在俯仰奇点插值欧拉角。
                const [i, j, k] = basis(pose);
                const [u, v, w] = i.map((a, n) => (a * x + j[n] * y + k[n] * z) / magnitude);
                const h = Math.hypot(u, v);
                if (h > 1e-7 || w < 0) {
                    const gain = gyro || recentGyro ? this.blend : 1;
                    const half = gain * Math.atan2(h, w) / 2;
                    const s = Math.sin(half);
                    const axis = h > 1e-7 ? [v / h, -u / h] : [1, 0];
                    pose = unit(product([Math.cos(half), axis[0] * s, axis[1] * s, 0], pose));
                }
            }
            if (gyro) this.lastGyro = time;
            const source = gravity ? (gyro ? '六轴互补滤波' : '加速度计') : '陀螺仪';
            return commit(source, pose, true);
        }
    }

    function line(ctx, a, b, color, width = 1) {
        ctx.strokeStyle = color;
        ctx.lineWidth = width;
        ctx.beginPath();
        ctx.moveTo(...a);
        ctx.lineTo(...b);
        ctx.stroke();
    }

    function circle(ctx, x, y, radius, fill) {
        ctx.fillStyle = fill;
        ctx.beginPath();
        ctx.arc(x, y, radius, 0, 2 * Math.PI);
        ctx.fill();
    }

    function dial(ctx, tilt, azimuth, radius, theme) {
        const flatten = Math.cos(tilt * DEG);
        ctx.save();
        ctx.strokeStyle = theme.ring;
        ctx.lineWidth = 1;
        if (Math.abs(flatten) < .05) {
            line(ctx, [-radius, 0], [radius, 0], ctx.strokeStyle);
        } else {
            for (const fraction of [1, .52]) {
                ctx.beginPath();
                ctx.ellipse(0, 0, radius * fraction, radius * fraction * Math.abs(flatten), 0, 0, 2 * Math.PI);
                ctx.stroke();
                ctx.globalAlpha = .58;
            }
            for (let d = 0; d < 360; d += 5) {
                const a = (d + azimuth) * DEG;
                const tick = d % 30 === 0;
                const ratio = tick ? .94 : .976;
                const x = Math.cos(a) * radius, y = -Math.sin(a) * radius * flatten;
                ctx.globalAlpha = tick ? .64 : .3;
                line(ctx, [x * ratio, y * ratio], [x, y], theme.reference, tick ? 1.4 : 1);
            }
        }
        ctx.restore();
    }

    function referenceAxes(ctx, half, theme) {
        const scale = clamp(half / 140, .72, 1.25);
        const radius = Math.max(12, half - 9 * scale) / fixedBasis[2][1];
        const markers = [];
        ctx.save();
        ctx.lineCap = 'round';
        ctx.lineJoin = 'round';
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        ctx.font = '600 ' + clamp(13 * scale, 11, 15) + 'px system-ui, sans-serif';
        fixedBasis.forEach(([a, b], i) => {
            const x = a * radius, y = -b * radius;
            const length = Math.hypot(x, y), u = x / length, v = y / length;
            // 延伸至负半轴，零姿态时正半轴被彩色箭头覆盖也能看清参考方向。
            ctx.globalAlpha = .66;
            ctx.setLineDash([5 * scale, 4 * scale]);
            line(ctx, [-x, -y], [x, y], theme.reference, 1.35 * scale);
            ctx.setLineDash([]);
            ctx.globalAlpha = 1;
            circle(ctx, -x, -y, 2.6 * scale, theme.label);
            ctx.stroke();
            const tip = 7 * scale;
            for (const sign of [-1, 1])
                line(ctx, [x, y], [x - tip * (u + sign * .48 * v), y - tip * (v - sign * .48 * u)],
                    theme.reference, 1.7 * scale);
            markers.push([x - u * tip * .45, y - v * tip * .45, tip * .6], [-x, -y, 3 * scale]);

            // 固定标注沿箭头侧边排布，避开零姿态下彩色轴的圆形标签。
            const lx = x + (i === 2 ? 16 : Math.sign(x) * 9) * scale;
            const ly = y + (i === 2 ? 3 : -13) * scale;
            ctx.fillStyle = theme.reference;
            ctx.fillText('XYZ'[i] + '₀', lx, ly);
            markers.push([lx, ly, Math.max(8, 9 * scale)]);
        });
        ctx.restore();
        return markers;
    }

    function arrow(ctx, axis, size, guides) {
        const {x, y, depth, length, color} = axis;
        if (length < 8 * size) return;
        ctx.save();
        ctx.rotate(Math.atan2(y, x));
        if (guides && length > 55) {
            for (let i = 1; i <= 4; ++i) {
                const at = length * i / 5;
                line(ctx, [at, -6 * size], [at, 6 * size], color.line + '93');
            }
        }
        const base = length * .84;
        const width = 3.4 * size, r = 9.5 * size;
        const metal = ctx.createLinearGradient(0, -width, 0, width);
        metal.addColorStop(0, color.line);
        metal.addColorStop(.28, color.lit);
        metal.addColorStop(.57, color.line);
        metal.addColorStop(1, color.shade);
        ctx.fillStyle = metal;
        ctx.fillRect(0, -width, base, width * 2);

        const cone = ctx.createLinearGradient(0, -r, 0, r);
        cone.addColorStop(0, color.lit);
        cone.addColorStop(.42, color.line);
        cone.addColorStop(1, color.shade);
        ctx.fillStyle = cone;
        ctx.beginPath();
        ctx.moveTo(base, -r);
        ctx.lineTo(length, 0);
        ctx.lineTo(base, r);
        ctx.closePath();
        ctx.fill();
        if (depth < 0) ctx.fillStyle = color.shade;
        ctx.beginPath();
        ctx.ellipse(base, 0, Math.abs(depth) * r, r, 0, 0, 2 * Math.PI);
        ctx.fill();
        ctx.restore();
    }

    // 从轴尖向两侧找最近的空位。小尺寸分析图中，三根轴投影到同一方向时还需第二圈候选点。
    const labelOffsets = [[1, 0]];
    for (const [along, across] of [[.75, 1], [0, 1], [1, 1.5], [1.5, 0], [0, 1.7], [-.6, 1.2],
        [1.6, 1], [2, 0], [.5, 2], [-1, 2], [2, 1.5], [2.5, 0], [-1, 1.5]]) {
        labelOffsets.push([along, across]);
        if (across) labelOffsets.push([along, -across]);
    }

    function triad(ctx, quaternion, radius, guides, theme, markers, pan, bounds) {
        const size = clamp(radius / 165, .64, 1.6);
        const axes = basis(quaternion).map(([x, y, z], index) => ({
            x: x * radius, y: -y * radius, depth: z, length: Math.hypot(x, y) * radius,
            color: theme.axes[index], name: 'XYZ'[index]
        }));
        if (guides) {
            ctx.setLineDash([5, 5]);
            for (const {x, y, color} of axes) {
                // 与固定虚线重合时只保留一条，避免两种节距叠成实线。
                if (!pan.x && !pan.y && fixedBasis.some(([a, b]) => Math.abs(a * y + b * x) < 2)) continue;
                line(ctx, [0, 0], [-.86 * x, -.86 * y], color.line + '85', 1.2);
            }
            ctx.setLineDash([]);
        }
        axes.sort((a, b) => a.depth - b.depth);
        for (const axis of axes) arrow(ctx, axis, size, guides);

        const r = 9 * size;
        const hub = ctx.createRadialGradient(-.35 * r, -.4 * r, 0, -.35 * r, -.4 * r, 1.45 * r);
        hub.addColorStop(0, '#f4f4f6');
        hub.addColorStop(.55, '#c3c3c8');
        hub.addColorStop(1, '#77777e');
        circle(ctx, 0, 0, r + 1.5, theme.reference);
        circle(ctx, 0, 0, r, hub);

        const diameter = radius < 90 ? 19 : 27;
        ctx.font = '600 ' + (radius < 90 ? 11 : 14) + 'px system-ui, sans-serif';
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        const labels = markers.map(([x, y, r]) => [x - pan.x, y - pan.y, r]);
        labels.push([0, 0, r]);
        for (const {x, y, depth, length, color, name} of axes) {
            // 轴正对相机时改用点或叉，防止零投影导致方向标签消失。
            const endOn = length < 8 * size;
            const u = endOn ? Math.SQRT1_2 : x / length;
            const v = endOn ? Math.SQRT1_2 : y / length;
            const gap = diameter * (endOn ? 1.08 : .77);
            // 优先沿轴线标注；接近固定端点、相邻轴名或边界时，仅移动前景文字。
            let lx, ly, best = -Infinity;
            for (const [along, across] of labelOffsets) {
                const px = x + u * gap * along - v * diameter * across;
                const py = y + v * gap * along + u * diameter * across;
                let space = Math.min(bounds.x - Math.abs(px + pan.x), bounds.y - Math.abs(py + pan.y));
                for (const [a, b, extent] of labels)
                    space = Math.min(space, Math.hypot(px - a, py - b) - extent);
                if (space > best) {
                    best = space;
                    lx = px;
                    ly = py;
                }
                if (space >= diameter / 2 + 2) break;
            }
            labels.push([lx, ly, diameter / 2]);
            circle(ctx, lx, ly, diameter / 2, theme.label);
            ctx.lineWidth = 1.3;
            ctx.strokeStyle = color.line;
            ctx.stroke();
            ctx.fillStyle = color.ink;
            ctx.fillText(name, lx, ly + .6);
            if (endOn) {
                if (depth > 0) circle(ctx, 0, 0, r * .37, color.shade);
                else for (const sign of [-1, 1]) {
                    const a = r * .42;
                    line(ctx, [-a, -a * sign], [a, a * sign], color.shade, 2.2);
                }
            }
        }
    }

    // 目标角采用与实测姿态相同的旋转顺序和相机投影，虚线端点不随采样漂移。
    function targetAxes(ctx, quaternion, radius, theme, markers, pan) {
        ctx.save();
        ctx.lineCap = 'round';
        basis(quaternion).forEach(([a, b], i) => {
            const x = a * radius, y = -b * radius;
            if (Math.hypot(x, y) < 9) return;
            const color = theme.axes[i].line;
            ctx.setLineDash([4, 4]);
            line(ctx, [0, 0], [x, y], color, 1.5);
            ctx.setLineDash([]);
            circle(ctx, x, y, 3.5, theme.label);
            ctx.stroke();
            markers.push([x + pan.x, y + pan.y, 5]);
        });
        ctx.restore();
    }

    window.AxisView = class AxisView {
        constructor(canvas) {
            this.canvas = canvas;
            this.ctx = canvas.getContext('2d');
            this.model = new Orientation();
            this.guides = true;
            this.angleGuides = window.AngleGuides?.attach(this);
            this.applyTheme();
            this.bindCamera();
            this.home();
            this.observer = new ResizeObserver(() => this.draw());
            this.observer.observe(canvas);
        }

        get angles() { return angles(this.model.shown); }
        get mode() { return this.model.mode; }
        get valid() { return this.model.last !== null; }
        get relative() { return this.model.reference !== null; }

        applyTheme() {
            this.theme = axisTheme();
            if (this.canvas.id === 'triad') {
                document.querySelectorAll('#angles b').forEach((label, index) => {
                    label.style.color = this.theme.axes[index].ink;
                });
            }
            if (this.pan) this.draw();
        }

        configure(settings) {
            this.model.configure(settings);
            this.draw();
        }

        update(samples) {
            let changed = false;
            for (const sample of samples) {
                if (this.model.feed(sample)) changed = true;
            }
            if (changed) this.draw();
            return changed;
        }

        // 专业姿态页与 C++ 共享已归零、已映射的四元数，浏览器只保留相机状态。
        showModel(data) {
            const [azimuth, tilt, revision] = data.camera;
            this.telemetry = data;
            this.guides = data.guides;
            if (this.cameraRevision !== revision) {
                this.cameraRevision = revision;
                this.camera(azimuth, tilt);
            } else this.draw();
        }

        drawReadings(w, h) {
            const {ctx, telemetry} = this;
            const values = Object.values(angles(telemetry.quaternion));
            ctx.fillStyle = this.theme.reference;
            ctx.font = '12px system-ui, sans-serif';
            ctx.textBaseline = 'middle';
            ctx.textAlign = 'left';
            ctx.fillText(telemetry.source + (telemetry.relative ? '  ·  相对姿态' : ''), 16, 19, w - 32);
            if (w > 510) {
                ctx.textAlign = 'right';
                ctx.fillText('拖动旋转   ·   滚轮缩放   ·   双击复位', w - 16, 19);
            }
            ctx.textAlign = 'center';
            ctx.font = '600 14px system-ui, sans-serif';
            ['横滚 Roll', '俯仰 Pitch', '偏航 Yaw'].forEach((name, i) => {
                ctx.fillStyle = this.theme.axes[i].ink;
                const text = telemetry.valid ? values[i].toFixed(2) + '°' : '—';
                ctx.fillText((w < 550 ? name.slice(0, 2) : name) + '   ' + text,
                    (i + .5) * w / 3, h - 22, w / 3 - 12);
            });
        }

        reset() {
            this.model.clear();
            this.draw();
        }

        zero() {
            this.model.zero();
            this.draw();
            return this.relative;
        }

        camera(azimuth, tilt) {
            this.azimuth = azimuth;
            this.tilt = tilt;
            this.zoom = 1;
            this.pan = {x: 0, y: 0};
            this.draw();
        }

        home() { this.camera(homeAzimuth, homeTilt); }

        bindCamera() {
            const canvas = this.canvas;
            canvas.style.touchAction = 'none';
            canvas.style.cursor = 'grab';
            canvas.tabIndex = 0;
            canvas.addEventListener('contextmenu', event => event.preventDefault());
            canvas.addEventListener('dblclick', () => this.home());
            canvas.addEventListener('keydown', event => {
                if (event.key === 'Home') {
                    event.preventDefault();
                    this.home();
                }
            });
            let drag;
            canvas.addEventListener('pointerdown', event => {
                if (!event.isPrimary) return;
                canvas.setPointerCapture(event.pointerId);
                drag = {x: event.clientX, y: event.clientY, pan: event.button === 2 || event.shiftKey};
                canvas.style.cursor = 'grabbing';
            });
            canvas.addEventListener('lostpointercapture', () => {
                drag = null;
                canvas.style.cursor = 'grab';
            });
            canvas.addEventListener('pointermove', event => {
                if (!drag || !canvas.hasPointerCapture(event.pointerId)) return;
                const dx = event.clientX - drag.x, dy = event.clientY - drag.y;
                drag.x = event.clientX;
                drag.y = event.clientY;
                if (drag.pan) {
                    this.pan.x += dx;
                    this.pan.y += dy;
                } else {
                    this.azimuth = wrap(this.azimuth - dx * .5);
                    this.tilt = clamp(this.tilt + dy * .5, -180, 180);
                }
                this.draw();
            });
            canvas.addEventListener('wheel', event => {
                event.preventDefault();
                const zoom = clamp(this.zoom * Math.pow(1.15, -Math.sign(event.deltaY)), .25, 6);
                const x = event.offsetX - canvas.clientWidth / 2;
                const y = event.offsetY - canvas.clientHeight / 2;
                this.pan.x = x + (this.pan.x - x) * zoom / this.zoom;
                this.pan.y = y + (this.pan.y - y) * zoom / this.zoom;
                this.zoom = zoom;
                this.draw();
            }, {passive: false});
        }

        draw() {
            const {canvas, ctx} = this;
            const w = canvas.clientWidth, h = canvas.clientHeight;
            if (!w || !h) return;
            const ratio = window.devicePixelRatio || 1;
            const px = Math.round(w * ratio), py = Math.round(h * ratio);
            if (canvas.width !== px) canvas.width = px;
            if (canvas.height !== py) canvas.height = py;
            ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
            ctx.clearRect(0, 0, w, h);
            ctx.save();
            ctx.translate(w / 2, h / 2);
            const bounds = {x: w / 2, y: this.telemetry ? h / 2 - 41 : h / 2};
            const half = Math.min(bounds.x, bounds.y);
            const radius = Math.max(16, half - clamp(half * .36, 32, 37)) * this.zoom;
            const camera = product(rotation(-this.tilt, 0, 0), rotation(0, 0, this.azimuth));
            const theme = this.theme;
            const markers = referenceAxes(ctx, half, theme);
            ctx.translate(this.pan.x, this.pan.y);
            if (this.guides) dial(ctx, this.tilt, this.azimuth, radius, theme);
            const attitude = this.telemetry?.quaternion || this.model.shown;
            if (this.angleGuides?.visible) {
                const valid = this.telemetry ? this.telemetry.valid : this.valid;
                const target = this.angleGuides.update(valid ? angles(attitude) : null);
                targetAxes(ctx, product(camera, rotation(...target)), radius, theme, markers, this.pan);
            }
            triad(ctx, product(camera, attitude),
                radius, this.guides, theme, markers, this.pan, bounds);
            ctx.restore();
            if (this.telemetry) this.drawReadings(w, h);
        }
    };
})();
