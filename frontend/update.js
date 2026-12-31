// 下载和运行安装程序必须分别确认。收起面板只改变可见性，不取消后台任务。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const status = {
        idle: '检查是否有可用更新', checking: '正在检查更新…', current: '当前已是最新版本',
        available: '发现新版本', downloading: '正在下载安装包…', ready: '安装包已校验',
        launched: '安装程序已启动', error: '更新未完成，请重试。'
    };

    window.UpdatePanel = class UpdatePanel {
        constructor(post, size) {
            const panel = $('updatePanel'), trigger = $('version');
            const notes = $('releaseNotes');
            $('releaseDone').onclick = notes.querySelector('.close').onclick = () => notes.close();
            this.size = size;
            this.current = $('versionNumber').textContent;
            const send = action => post('update', {action});
            const show = open => {
                panel.hidden = !open;
                trigger.setAttribute('aria-expanded', String(open));
                if (open) {
                    $('updateClose').focus();
                    if (this.phase === 'idle') send('check');
                }
            };
            trigger.onclick = () => show(panel.hidden);
            $('updateClose').onclick = () => {
                show(false);
                trigger.focus();
            };
            for (const action of ['Check', 'Download', 'Cancel', 'Launch', 'Folder', 'Releases'])
                $('update' + action).onclick = () => send(action.toLowerCase());
            $('updateAuto').onchange = event => post('update', {action: 'toggleAuto', enabled: event.target.checked});
            document.addEventListener('pointerdown', e => {
                if (!panel.hidden && !panel.contains(e.target) && !trigger.contains(e.target)) show(false);
            });
            document.addEventListener('keydown', e => {
                if (!panel.hidden && e.key === 'Escape' && !document.querySelector('dialog[open]')) {
                    e.preventDefault();
                    $('updateClose').click();
                }
            });
            this.render({phase: 'idle'});
        }

        setTemporary(temporary) {
            const trigger = $('version');
            if (trigger.disabled === temporary) return;
            trigger.disabled = temporary;
            trigger.title = temporary ? '请在主窗口检查更新' : '检查更新';
            trigger.setAttribute('aria-label', 'WaveTrace ' + this.current + '，' + trigger.title);
        }

        setNotes({current, notes, show}) {
            if (!notes || this.notesVersion === current) return;
            this.notesVersion = current;
            $('releaseVersion').textContent = 'v' + current;
            const body = $('releaseBody');
            body.replaceChildren();
            // 只显示内置更新日志里的标题和文字，不执行 HTML 或外部链接。
            for (const line of notes.split('\n').map(s => s.trim()).filter(Boolean)) {
                const node = document.createElement(line.startsWith('### ') ? 'h3' : 'p');
                node.textContent = line.replace(/^(### |- )/, '').replace(/[`]|\*\*/g, '');
                body.append(node);
            }
            $('showReleaseNotes').hidden = false;
            if (show) this.openNotes();
        }

        openNotes() {
            const dialog = $('releaseNotes');
            if (dialog.open) return;
            const blocker = document.querySelector('dialog[open]');
            if (blocker) {
                blocker.addEventListener('close', () => this.openNotes(), {once:true});
                return;
            }
            dialog.showModal();
            $('releaseBody').scrollTop = 0;
        }

        render({phase, current, latest, message, summary, size, progress, autoCheck}) {
            if (!Object.hasOwn(status, phase)) return;
            const available = phase === 'available', ready = phase === 'ready';
            const transfer = phase === 'downloading';
            const hasSize = Number.isFinite(size) && size > 0;
            const percent = Number.isFinite(progress) ? Math.max(0, Math.min(100, Math.floor(progress))) : 0;
            this.phase = phase;
            this.current = current || this.current;
            $('updatePanel').dataset.phase = phase;
            $('updateCurrent').textContent = $('versionNumber').textContent = this.current;
            $('updateLatest').textContent = latest || (phase === 'current' ? this.current : '—');
            if (typeof autoCheck === 'boolean') $('updateAuto').checked = autoCheck;

            // 只更新版本入口。自动检查的任何结果都不能弹出窗口或抢走焦点。
            const flag = available ? '有新版' : ready ? '待安装' : transfer ? percent + '%' : '';
            $('versionFlag').textContent = flag;
            $('versionFlag').hidden = !flag;
            $('version').classList.toggle('highlight', !!flag);
            const title = flag ? status[phase] + (latest ? ' ' + latest : '') : '检查更新';
            $('version').title = title;
            $('version').setAttribute('aria-label', 'WaveTrace ' + this.current + '，' + title);

            const description = message || status[phase];
            if ($('updateStatus').textContent !== description) $('updateStatus').textContent = description;
            const note = available && typeof summary === 'string' ? summary.trim() : '';
            $('updateSummary').textContent = note;
            $('updateSummary').hidden = !note;
            $('updateNote').hidden = !available;
            $('updateTransfer').hidden = !transfer && !(available && hasSize);
            $('updateSize').textContent = hasSize ? '安装包 ' + this.size(size) : '';
            $('updateProgress').hidden = $('updatePercent').hidden = !transfer;
            $('updateProgress').value = percent;
            $('updatePercent').textContent = percent + '%';

            $('updateCheck').hidden = transfer || ready || phase === 'checking';
            $('updateCheck').textContent = phase === 'error' ? '重试' : phase === 'idle' ? '检查更新' : '重新检查';
            $('updateCheck').classList.toggle('primary', !available);
            $('updateCancel').hidden = phase !== 'checking' && phase !== 'downloading';
            $('updateDownload').hidden = !available;
            $('updateReleases').hidden = phase !== 'error';
            $('updateLaunch').hidden = !ready;
            $('updateFolder').hidden = !ready && phase !== 'launched';
        }
    };
})();
