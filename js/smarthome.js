// Smart Home Tools page. Plain JS; talks to api/plugin-apis/SmartHome/.
(function () {
    'use strict';
    var API = 'api/plugin-apis/SmartHome';
    var PLUGIN = 'fpp-plugin-smarthome-tools';
    var root = document.getElementById('sht');
    var state = { devices: [], brands: [], channelBase: 0, endChannel: 0, overlaps: [], scanRanges: '' };
    var job = null;
    var lastFound = [];

    function $(id) { return document.getElementById(id); }
    function esc(s) {
        return String(s === undefined || s === null ? '' : s).replace(/[&<>"']/g, function (c) {
            return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
        });
    }
    function api(path, method, body) {
        var opts = { method: method || 'GET', headers: {} };
        if (body !== undefined) {
            opts.headers['Content-Type'] = 'application/json';
            opts.body = JSON.stringify(body);
        }
        return fetch(API + path, opts).then(function (r) {
            return r.json().catch(function () { return {}; }).then(function (j) {
                if (!r.ok) { throw new Error(j.error || ('HTTP ' + r.status)); }
                return j;
            });
        });
    }
    function toast(msg) {
        var t = $('shtToast');
        t.textContent = msg;
        t.style.display = 'block';
        clearTimeout(toast.timer);
        toast.timer = setTimeout(function () { t.style.display = 'none'; }, 2600);
    }
    function brandLabel(b) {
        for (var i = 0; i < state.brands.length; i++) {
            if (state.brands[i].brand === b) { return state.brands[i].label; }
        }
        return b;
    }
    function kindIcon(kind) {
        if (kind === 'plug' || kind === 'outlet') { return 'fas fa-plug'; }
        if (kind === 'pixels') { return 'fas fa-braille'; }
        return 'fas fa-lightbulb';
    }
    function kindLabel(kind) {
        return { 'light-rgb': 'Colour light', 'light-white': 'White light', 'plug': 'Plug', 'outlet': 'Outlet', 'pixels': 'Pixel lights' }[kind] || kind;
    }
    function ago(ts) {
        if (!ts) { return 'not seen yet'; }
        var s = Math.max(0, Math.round(Date.now() / 1000 - ts));
        if (s < 90) { return 'seen just now'; }
        if (s < 3600) { return 'seen ' + Math.round(s / 60) + ' min ago'; }
        if (s < 86400) { return 'seen ' + Math.round(s / 3600) + ' h ago'; }
        return 'seen ' + Math.round(s / 86400) + ' d ago';
    }
    function hex(n) { return ('0' + n.toString(16)).slice(-2); }

    // ---- tabs -------------------------------------------------------------
    root.querySelectorAll('.sht-tab').forEach(function (b) {
        b.addEventListener('click', function () { showTab(b.getAttribute('data-tab')); });
    });
    function showTab(name) {
        root.querySelectorAll('.sht-tab').forEach(function (b) { b.classList.toggle('active', b.getAttribute('data-tab') === name); });
        root.querySelectorAll('.sht-panel').forEach(function (p) { p.classList.toggle('active', p.id === 'sht-' + name); });
        try { localStorage.setItem('shtTab', name); } catch (e) {}
        if (name === 'xlights') { renderXlights(); }
        if (name === 'groups') { renderGroups(); }
    }

    // ---- load ---------------------------------------------------------------
    function load() {
        return api('/devices').then(function (d) {
            state = d;
            render();
        }).catch(function (e) {
            $('shtDeviceGrid').innerHTML = '<div class="sht-empty"><span class="big"><i class="fas fa-plug"></i></span>' +
                'Smart Home Tools isn\'t answering (' + esc(e.message) + '). If FPPD was just restarted, give it a few seconds.</div>';
        });
    }

    function render() {
        $('shtCountDevices').textContent = state.devices.length ? '(' + state.devices.length + ')' : '';
        var online = 0, on = 0, show = 0;
        state.devices.forEach(function (d) {
            if (d.status && d.status.online) { online++; }
            if (d.status && d.status.on === 1) { on++; }
            if (d.owner === 'sequence') { show++; }
        });
        $('shtStats').innerHTML = state.devices.length
            ? '<span class="sht-stat"><b>' + online + '</b>/' + state.devices.length + ' online</span>' +
              '<span class="sht-stat"><b>' + on + '</b> on</span>' +
              '<span class="sht-stat"><b>' + show + '</b> in shows</span>'
            : '';
        fillFilters();
        renderDevices();
        renderChips();
        if (!$('shtRanges').value && state.scanRanges) { $('shtRanges').value = state.scanRanges; }
        if ($('sht-groups').classList.contains('active')) { renderGroups(); }
        if ($('sht-xlights').classList.contains('active')) { renderXlights(); }
    }

    function fillFilters() {
        var bSel = $('shtFilterBrand'), gSel = $('shtFilterGroup');
        var b = bSel.value, g = gSel.value;
        var brands = {}, groups = {};
        state.devices.forEach(function (d) { brands[d.brand] = 1; if (d.group) { groups[d.group] = 1; } });
        bSel.innerHTML = '<option value="">All brands</option>' + Object.keys(brands).sort().map(function (k) {
            return '<option value="' + esc(k) + '">' + esc(brandLabel(k)) + '</option>';
        }).join('');
        gSel.innerHTML = '<option value="">All groups</option>' + Object.keys(groups).sort().map(function (k) {
            return '<option value="' + esc(k) + '">' + esc(k) + '</option>';
        }).join('');
        bSel.value = b;
        gSel.value = g;
    }

    // ---- devices ------------------------------------------------------------
    function filtered() {
        var q = $('shtSearch').value.trim().toLowerCase();
        var b = $('shtFilterBrand').value, g = $('shtFilterGroup').value, o = $('shtFilterOwner').value;
        return state.devices.filter(function (d) {
            if (b && d.brand !== b) { return false; }
            if (g && d.group !== g) { return false; }
            if (o && d.owner !== o) { return false; }
            if (!q) { return true; }
            return [d.name, d.ip, d.group, d.brand, brandLabel(d.brand), d.model, d.mac].join(' ').toLowerCase().indexOf(q) >= 0;
        }).sort(function (a, c) { return (a.name || a.ip).localeCompare(c.name || c.ip); });
    }

    function deviceCard(d) {
        var st = d.status || {};
        var isLight = d.kind === 'light-rgb' || d.kind === 'light-white' || d.kind === 'pixels';
        var h = '<div class="sht-card' + (st.on === 1 ? ' is-on' : '') + (st.online ? '' : ' offline') + '" data-id="' + esc(d.id) + '">';
        h += '<div class="sht-menu"><button class="sht-iconbtn" data-act="menu" title="More"><i class="fas fa-ellipsis-h"></i></button></div>';
        h += '<div class="sht-card-top"><div class="sht-icon"><i class="' + kindIcon(d.kind) + '"></i></div><div class="grow">';
        h += '<div class="sht-brand">' + esc(brandLabel(d.brand)) + '</div>';
        h += '<div class="sht-name">' + esc(d.name || d.ip) + '</div>';
        h += '<div class="sht-sub"><span class="sht-dot ' + (st.online ? 'ok' : (st.lastSeen ? 'bad' : '')) + '"></span>' +
             (st.online ? 'Online' : (st.lastSeen ? 'Offline' : 'Not checked yet')) + ' &middot; ' + esc(ago(st.lastSeen)) + '</div>';
        h += '</div></div>';
        h += '<div class="sht-row">';
        h += '<label class="sht-switch" title="On / off"><input type="checkbox" data-act="power"' + (st.on === 1 ? ' checked' : '') + '><span></span></label>';
        if (isLight && (d.kind !== 'pixels' || d.brand === 'wled')) {
            h += '<input type="range" min="1" max="100" value="' + (st.level > 0 ? st.level : 100) + '" data-act="level" class="grow" title="Brightness">';
        } else {
            h += '<span class="grow sht-sub">' + esc(kindLabel(d.kind)) + (d.outlet > 0 && d.brand !== 'hue' ? ' ' + d.outlet : '') + '</span>';
        }
        if (d.kind === 'light-rgb' || d.kind === 'pixels') {
            h += '<input type="color" value="#ffffff" data-act="color" title="Colour">';
        }
        h += '</div>';
        if (d.brand === 'wled') {
            h += '<div class="sht-row"><select data-act="preset" class="grow" title="WLED preset">' + presetOptions(d.id, st.preset) + '</select></div>';
        }
        h += '<div class="sht-row">';
        h += '<span class="sht-pill ' + (d.owner === 'sequence' ? 'show' : '') + '">' + (d.owner === 'sequence' ? 'In shows' : 'Home / commands') + '</span>';
        if (d.group) { h += '<span class="sht-pill gold">' + esc(d.group) + '</span>'; }
        if (d.channelStart > 0) {
            h += '<span class="sht-pill">Ch ' + d.channelStart + (d.channelCount > 1 ? '&ndash;' + (d.channelStart + d.channelCount - 1) : '') + '</span>';
        }
        if (st.movedFrom) { h += '<span class="sht-pill gold" title="Found again by its MAC address">Moved from ' + esc(st.movedFrom) + '</span>'; }
        if (d.extra && d.extra.slow) { h += '<span class="sht-pill warn" title="This device takes about one command a second">Slow</span>'; }
        h += '</div>';
        h += '<div class="sht-sub">' + esc(d.ip) + (d.mac ? ' &middot; ' + esc(d.mac) : '') + (d.model ? ' &middot; ' + esc(d.model) : '') +
             (st.detail && !st.online ? '<br>' + esc(st.detail) : '') + '</div>';
        h += '</div>';
        return h;
    }

    // WLED presets, read from each controller once per page load.
    var presets = {};
    function presetOptions(id, current) {
        var list = presets[id];
        var h = '<option value="">' + (list === undefined ? 'Loading presets…' : (list && list.length ? 'Start a preset…' : 'No presets saved')) + '</option>';
        (list || []).forEach(function (p) {
            h += '<option value="' + p.id + '"' + (p.id === current ? ' selected' : '') + '>' + (p.id === current ? '▶ ' : '') + p.id + ' · ' + esc(p.name) + '</option>';
        });
        return h;
    }
    // Preset names saved on any of these WLEDs, in preset-number order.
    function presetNames(devs) {
        var byId = [], seen = {};
        devs.forEach(function (d) {
            (presets[d.id] || []).forEach(function (p) { (byId[p.id] = byId[p.id] || []).push(p.name); });
        });
        var out = [];
        byId.forEach(function (names) {
            (names || []).forEach(function (n) { var k = n.toLowerCase(); if (!seen[k]) { seen[k] = 1; out.push(n); } });
        });
        return out;
    }
    function wledOf(devs) { return devs.filter(function (d) { return d.brand === 'wled'; }); }
    // A preset picker for several WLEDs at once: starts the preset with that
    // name on each one that has it.
    function bulkPresetSelect(devs, attr) {
        var names = presetNames(devs);
        if (!names.length) { return ''; }
        return '<select ' + attr + ' title="Start a preset on every WLED here that has it"><option value="">WLED preset…</option>' +
            names.map(function (n) { return '<option value="' + esc(n) + '">' + esc(n) + '</option>'; }).join('') + '</select>';
    }
    function renderBulkPreset() {
        var h = bulkPresetSelect(wledOf(filtered()), 'id="shtBulkPreset"');
        var box = $('shtBulkPresetBox');
        if (box.innerHTML !== h && !(document.activeElement && document.activeElement.id === 'shtBulkPreset')) { box.innerHTML = h; }
    }
    function loadPresets() {
        state.devices.forEach(function (d) {
            if (d.brand !== 'wled' || (d.id in presets)) { return; }
            presets[d.id] = undefined;
            api('/device/' + encodeURIComponent(d.id) + '/presets').then(function (r) {
                presets[d.id] = r.presets || null;
            }).catch(function () { presets[d.id] = null; }).then(function () {
                var sel = root.querySelector('.sht-card[data-id="' + d.id.replace(/"/g, '\\"') + '"] select[data-act=preset]');
                if (sel) { sel.innerHTML = presetOptions(d.id, d.status && d.status.preset); }
                renderBulkPreset();
                if ($('sht-groups').classList.contains('active')) { renderGroups(); }
            });
        });
    }

    function renderDevices() {
        var list = filtered();
        var grid = $('shtDeviceGrid');
        if (!state.devices.length) {
            grid.innerHTML = '<div class="sht-empty" style="grid-column:1/-1"><span class="big"><i class="fas fa-search"></i></span>' +
                'No devices yet. <a href="#" data-goto="discover">Discover your lights and plugs</a>.</div>';
            return;
        }
        if (!list.length) {
            grid.innerHTML = '<div class="sht-empty" style="grid-column:1/-1">Nothing matches the filters.</div>';
            return;
        }
        grid.innerHTML = list.map(deviceCard).join('');
        loadPresets();
        renderBulkPreset();
    }

    function deviceById(id) {
        for (var i = 0; i < state.devices.length; i++) { if (state.devices[i].id === id) { return state.devices[i]; } }
        return null;
    }

    function control(ids, body, quiet) {
        body.ids = ids;
        return api('/control', 'POST', body).then(function (r) {
            if (!quiet) { toast(r.ok + ' of ' + r.total + ' done'); }
            setTimeout(load, 300);
            return r;
        }).catch(function (e) { toast('Failed: ' + e.message); });
    }

    var levelTimer = null;
    root.addEventListener('change', function (ev) {
        var t = ev.target;
        var card = t.closest && t.closest('.sht-card');
        if (!card || !card.getAttribute('data-id')) { return; }
        var id = card.getAttribute('data-id');
        var act = t.getAttribute('data-act');
        if (act === 'power') {
            control([id], { action: t.checked ? 'on' : 'off' }, true);
        } else if (act === 'color') {
            var v = t.value;
            control([id], { action: 'color', r: parseInt(v.substr(1, 2), 16), g: parseInt(v.substr(3, 2), 16), b: parseInt(v.substr(5, 2), 16), level: 100 }, true);
        } else if (act === 'preset') {
            if (t.value) { control([id], { action: 'preset', preset: parseInt(t.value, 10) }); }
        } else if (act === 'level') {
            clearTimeout(levelTimer);
            var val = parseInt(t.value, 10);
            levelTimer = setTimeout(function () { control([id], { action: 'level', level: val }, true); }, 150);
        }
    });

    root.addEventListener('click', function (ev) {
        var t = ev.target.closest ? ev.target.closest('[data-act],[data-goto]') : null;
        if (!t) { return; }
        if (t.hasAttribute('data-goto')) {
            ev.preventDefault();
            showTab(t.getAttribute('data-goto'));
            return;
        }
        var act = t.getAttribute('data-act');
        var card = t.closest('.sht-card');
        var id = card ? card.getAttribute('data-id') : null;
        if (act === 'menu' && id) { editDevice(deviceById(id)); }
    });

    $('shtBulkPresetBox').addEventListener('change', function (ev) {
        var t = ev.target;
        if (!t.value) { return; }
        var ids = wledOf(filtered()).map(function (d) { return d.id; });
        control(ids, { action: 'preset', preset: t.value });
        t.value = '';
    });
    $('shtSearch').addEventListener('input', renderDevices);
    ['shtFilterBrand', 'shtFilterGroup', 'shtFilterOwner'].forEach(function (k) { $(k).addEventListener('change', renderDevices); });
    $('shtRefresh').addEventListener('click', function () {
        var b = $('shtRefresh');
        b.disabled = true;
        api('/control', 'POST', { targets: 'all', action: 'refresh' }).then(function (r) {
            toast(r.ok + ' of ' + r.total + ' answered');
            return load();
        }).finally(function () { b.disabled = false; });
    });
    $('shtAllOff').addEventListener('click', function () {
        var ids = filtered().map(function (d) { return d.id; });
        if (!ids.length) { return; }
        if (!confirm('Turn off the ' + ids.length + ' device(s) shown?')) { return; }
        control(ids, { action: 'off' });
    });

    // ---- edit dialog --------------------------------------------------------
    function openModal(html) {
        $('shtDialog').innerHTML = html;
        $('shtModal').classList.add('open');
    }
    function closeModal() { $('shtModal').classList.remove('open'); $('shtDialog').classList.remove('wide'); }
    $('shtModal').addEventListener('click', function (ev) { if (ev.target.id === 'shtModal') { closeModal(); } });

    function editDevice(d) {
        if (!d) { return; }
        var groups = {};
        state.devices.forEach(function (x) { if (x.group) { groups[x.group] = 1; } });
        var h = '<h3>' + esc(d.name || d.ip) + '</h3><div class="sht-sub">' + esc(brandLabel(d.brand)) + ' &middot; ' + esc(kindLabel(d.kind)) + ' &middot; ' + esc(d.ip) + '</div>';
        h += '<div class="sht-field"><label>Name</label><input type="text" id="shtEdName" value="' + esc(d.name) + '"></div>';
        h += '<div class="sht-field"><label>Group</label><input type="text" id="shtEdGroup" list="shtGroupList" value="' + esc(d.group) + '" placeholder="e.g. Porch, Christmas trees">' +
             '<datalist id="shtGroupList">' + Object.keys(groups).map(function (g) { return '<option value="' + esc(g) + '">'; }).join('') + '</datalist></div>';
        h += '<div class="sht-field"><label>Who controls it</label><select id="shtEdOwner">' +
             '<option value="sequence"' + (d.owner === 'sequence' ? ' selected' : '') + '>Shows (gets channels for xLights and sequences)</option>' +
             '<option value="external"' + (d.owner !== 'sequence' ? ' selected' : '') + '>Home Assistant / schedule / commands only</option></select></div>';
        if (d.kind === 'light-white' || d.kind === 'light-rgb') {
            h += '<div class="sht-field"><label>White colour temperature for shows (K, 0 = leave it)</label><input type="number" id="shtEdKelvin" min="0" max="6500" step="100" value="' + (d.kelvin || 0) + '"></div>';
        }
        if (d.kind === 'plug' || d.kind === 'light-white' || d.kind === 'light-rgb') {
            h += '<div class="sht-field"><label>Kind</label><select id="shtEdKind">' + ['light-rgb', 'light-white', 'plug'].map(function (k) {
                return '<option value="' + k + '"' + (d.kind === k ? ' selected' : '') + '>' + kindLabel(k) + '</option>';
            }).join('') + '</select></div>';
        }
        if (d.brand === 'wled') {
            h += '<div class="sht-field"><label>In shows, drive it as</label><select id="shtEdKind">' +
                 '<option value="pixels"' + (d.kind === 'pixels' ? ' selected' : '') + '>Pixels: every LED its own channels (' + (d.pixelCount || 0) + ' &times; 3)</option>' +
                 '<option value="light-rgb"' + (d.kind === 'light-rgb' ? ' selected' : '') + '>One colour light: the whole strip on 3 channels</option></select></div>';
        }
        h += '<div class="sht-row"><button class="sht-btn" id="shtEdIdentify"><i class="fas fa-bolt"></i> Identify</button>' +
             '<button class="sht-btn ghost" id="shtEdRemove" style="color:var(--sht-bad)"><i class="fas fa-trash"></i> Remove</button>' +
             '<span class="grow"></span><button class="sht-btn ghost" id="shtEdCancel">Cancel</button><button class="sht-btn primary" id="shtEdSave">Save</button></div>';
        openModal(h);
        $('shtEdCancel').onclick = closeModal;
        $('shtEdIdentify').onclick = function () { control([d.id], { action: 'identify' }); };
        $('shtEdRemove').onclick = function () {
            if (!confirm('Remove ' + (d.name || d.ip) + ' from Smart Home Tools? (The device itself is not changed.)')) { return; }
            api('/device/' + encodeURIComponent(d.id), 'DELETE').then(function () { closeModal(); load(); });
        };
        $('shtEdSave').onclick = function () {
            var body = { name: $('shtEdName').value.trim(), group: $('shtEdGroup').value.trim(), owner: $('shtEdOwner').value };
            if ($('shtEdKelvin')) { body.kelvin = parseInt($('shtEdKelvin').value, 10) || 0; }
            if ($('shtEdKind')) { body.kind = $('shtEdKind').value; }
            api('/device/' + encodeURIComponent(d.id), 'POST', body).then(function (r) {
                closeModal();
                if (body.owner === 'sequence' && !state.channelBase) {
                    toast('Saved. Set the start channel on the xLights tab to give it channels.');
                } else {
                    toast('Saved');
                }
                load();
            }).catch(function (e) { toast('Failed: ' + e.message); });
        };
    }

    // ---- discover -----------------------------------------------------------
    var chosenBrands = null;
    function renderChips() {
        if (!state.brands.length) { return; }
        if (chosenBrands === null) {
            chosenBrands = {};
            var saved = null;
            try { saved = JSON.parse(localStorage.getItem('shtBrands') || 'null'); } catch (e) {}
            state.brands.forEach(function (b) { chosenBrands[b.brand] = saved ? saved.indexOf(b.brand) >= 0 : true; });
        }
        $('shtBrandChips').innerHTML = state.brands.map(function (b) {
            return '<button class="sht-chip' + (chosenBrands[b.brand] ? ' on' : '') + '" data-brand="' + esc(b.brand) + '">' + esc(b.label) + '</button>';
        }).join('');
    }
    $('shtBrandChips').addEventListener('click', function (ev) {
        var b = ev.target.getAttribute('data-brand');
        if (!b) { return; }
        chosenBrands[b] = !chosenBrands[b];
        try { localStorage.setItem('shtBrands', JSON.stringify(Object.keys(chosenBrands).filter(function (k) { return chosenBrands[k]; }))); } catch (e) {}
        renderChips();
    });
    try { $('shtLocal').checked = localStorage.getItem('shtLocal') === '1'; } catch (e) {}

    $('shtDiscoverGo').addEventListener('click', function () {
        var brands = Object.keys(chosenBrands || {}).filter(function (k) { return chosenBrands[k]; });
        if (!brands.length) { toast('Pick at least one brand'); return; }
        try { localStorage.setItem('shtLocal', $('shtLocal').checked ? '1' : '0'); } catch (e) {}
        $('shtDiscoverGo').disabled = true;
        $('shtFound').innerHTML = '';
        $('shtProgress').innerHTML = '<div class="live">Starting&hellip;</div>';
        api('/discover', 'POST', { brands: brands, ranges: $('shtRanges').value.trim(), local: $('shtLocal').checked })
            .then(function (r) { job = r.job; pollJob(); })
            .catch(function (e) { $('shtProgress').textContent = 'Discovery failed: ' + e.message; $('shtDiscoverGo').disabled = false; });
    });

    function pollJob() {
        api('/discover/' + job).then(function (r) {
            var p = r.progress || [];
            $('shtProgress').innerHTML = p.map(function (line, i) {
                return '<div class="' + (!r.done && i === p.length - 1 ? 'live' : '') + '">' + esc(line) + '</div>';
            }).join('') + (r.error ? '<div style="color:var(--sht-bad)">' + esc(r.error) + '</div>' : '');
            lastFound = r.found || [];
            renderFound(r.done);
            if (r.done) {
                $('shtDiscoverGo').disabled = false;
                load();
            } else {
                setTimeout(pollJob, 800);
            }
        }).catch(function () { setTimeout(pollJob, 1500); });
    }

    function foundCard(f, i, section) {
        var h = '<div class="sht-card" data-found="' + i + '">';
        h += '<div class="sht-card-top"><div class="sht-icon"><i class="' + kindIcon(f.outletNames && f.outletNames.length ? 'plug' : f.kind) + '"></i></div><div class="grow">';
        h += '<div class="sht-brand">' + esc(brandLabel(f.brand)) + '</div>';
        h += '<div class="sht-name">' + esc(f.name || f.ip) + '</div>';
        h += '<div class="sht-sub">' + esc(f.ip) + (f.mac ? ' &middot; ' + esc(f.mac) : '') + (f.model ? ' &middot; ' + esc(f.model) : '') + '</div>';
        h += '</div>';
        if (section === 'new') { h += '<input type="checkbox" class="sht-pick" checked title="Add this one">'; }
        h += '</div>';
        var bits = [f.extra && f.extra.bridge ? 'Bridge' : kindLabel(f.kind)];
        if (f.outletNames && f.outletNames.length) { bits = [f.outletNames.length + ' outlets: ' + f.outletNames.map(function (n, k) { return n || ('Outlet ' + (k + 1)); }).join(', ')]; }
        if (f.pixelCount) { bits.push(f.pixelCount + ' LEDs'); }
        h += '<div class="sht-sub">' + esc(bits.join(' · ')) + (f.protocol ? ' &middot; ' + esc(f.protocol) : '') + '</div>';
        if (f.note) { h += '<div class="sht-sub" style="color:var(--sht-gold)">' + esc(f.note) + '</div>'; }
        if (section === 'moved') {
            h += '<div class="sht-row"><span class="sht-pill gold">Was at ' + esc(f.match.movedFrom) + '</span><span class="grow"></span>' +
                 '<button class="sht-btn small primary" data-fact="moveip">Update IP</button></div>';
        } else if (section === 'pair') {
            h += '<div class="sht-row"><span class="grow"></span><button class="sht-btn small primary" data-fact="pair">Pair</button></div>';
        }
        h += '</div>';
        return h;
    }

    function renderFound(done) {
        var groups = { 'new': [], moved: [], added: [], pair: [], unsupported: [] };
        lastFound.forEach(function (f, i) {
            if (!f.supported) {
                (f.extra && f.extra.needsPairing ? groups.pair : groups.unsupported).push(i);
            } else {
                groups[f.match.status === 'moved' ? 'moved' : (f.match.status === 'added' ? 'added' : 'new')].push(i);
            }
        });
        var h = '';
        function section(key, title, sub, extra) {
            if (!groups[key].length) { return; }
            h += '<div class="sht-section"><h3>' + title + ' <span class="sht-count">' + groups[key].length + '</span></h3><span>' + sub + '</span></div>';
            if (extra) { h += extra; }
            h += '<div class="sht-grid">' + groups[key].map(function (i) { return foundCard(lastFound[i], i, key); }).join('') + '</div>';
        }
        section('new', 'New', 'Not added yet',
            '<div class="sht-bar"><input type="text" id="shtAddGroup" placeholder="Put them in a group (optional)">' +
            '<label class="sht-check"><input type="checkbox" id="shtAddShow"> Use in shows (give them channels)</label>' +
            '<button class="sht-btn primary" id="shtAddPicked"><i class="fas fa-plus"></i> Add selected</button></div>');
        section('moved', 'Moved', 'Same device (by MAC), new IP address');
        section('pair', 'Needs pairing', 'Press the bridge\'s link button, then Pair');
        section('unsupported', 'Found, can\'t control', 'See the note on each');
        section('added', 'Already added', '');
        if (!h && done) {
            h = '<div class="sht-empty"><span class="big"><i class="fas fa-wifi"></i></span>Nothing answered. If your devices are on another subnet or VLAN, enter its range under Also scan.</div>';
        }
        $('shtFound').innerHTML = h;
        var add = $('shtAddPicked');
        if (add) {
            add.onclick = function () {
                var picked = [];
                $('shtFound').querySelectorAll('.sht-card[data-found]').forEach(function (c) {
                    var cb = c.querySelector('.sht-pick');
                    if (cb && cb.checked) {
                        var f = JSON.parse(JSON.stringify(lastFound[parseInt(c.getAttribute('data-found'), 10)]));
                        f.group = $('shtAddGroup').value.trim();
                        f.owner = $('shtAddShow').checked ? 'sequence' : 'external';
                        picked.push(f);
                    }
                });
                if (!picked.length) { toast('Tick the devices to add'); return; }
                add.disabled = true;
                api('/devices', 'POST', { devices: picked }).then(function (r) {
                    toast('Added ' + r.added.length + ' device(s)');
                    return load().then(function () { return api('/discover/' + job); });
                }).then(function (r) { lastFound = r.found || []; renderFound(true); })
                  .catch(function (e) { toast('Failed: ' + e.message); add.disabled = false; });
            };
        }
    }

    $('shtFound').addEventListener('click', function (ev) {
        var b = ev.target.closest ? ev.target.closest('[data-fact]') : null;
        if (!b) { return; }
        var card = b.closest('.sht-card');
        var f = lastFound[parseInt(card.getAttribute('data-found'), 10)];
        var act = b.getAttribute('data-fact');
        b.disabled = true;
        if (act === 'moveip') {
            Promise.all(f.match.ids.map(function (id) { return api('/device/' + encodeURIComponent(id), 'POST', { ip: f.ip }); }))
                .then(function () { toast('Updated to ' + f.ip); b.textContent = 'Updated'; load(); })
                .catch(function (e) { toast('Failed: ' + e.message); b.disabled = false; });
        } else if (act === 'pair') {
            api('/pair', 'POST', { brand: f.brand, ip: f.ip }).then(function (r) {
                if (r.error) { toast(r.error); b.disabled = false; return; }
                toast('Paired. Run Discover again to see its lights.');
                b.textContent = 'Paired';
            }).catch(function (e) { toast('Failed: ' + e.message); b.disabled = false; });
        }
    });

    // ---- groups -------------------------------------------------------------
    function renderGroups() {
        var groups = {};
        state.devices.forEach(function (d) { if (d.group) { (groups[d.group] = groups[d.group] || []).push(d); } });
        var names = Object.keys(groups).sort();
        if (!names.length) {
            $('shtGroupGrid').innerHTML = '<div class="sht-empty" style="grid-column:1/-1"><span class="big"><i class="fas fa-layer-group"></i></span>No groups yet. Click <b>New group</b> to make one.</div>';
            return;
        }
        $('shtGroupGrid').innerHTML = names.map(function (n) {
            var list = groups[n];
            var on = list.filter(function (d) { return d.status && d.status.on === 1; }).length;
            var hasColor = list.some(function (d) { return d.kind === 'light-rgb' || d.kind === 'pixels'; });
            var presetSel = bulkPresetSelect(wledOf(list), 'data-gact="preset" class="grow"');
            return '<div class="sht-card' + (on ? ' is-on' : '') + '" data-group="' + esc(n) + '">' +
                '<div class="sht-card-top"><div class="sht-icon"><i class="fas fa-layer-group"></i></div><div class="grow">' +
                '<div class="sht-name">' + esc(n) + '</div><div class="sht-sub">' + list.length + ' devices, ' + on + ' on</div></div></div>' +
                '<div class="sht-sub">' + list.map(function (d) { return esc(d.name || d.ip); }).join(', ') + '</div>' +
                '<div class="sht-row"><button class="sht-btn small primary" data-gact="on">On</button><button class="sht-btn small" data-gact="off">Off</button>' +
                (hasColor ? '<input type="color" value="#ff0000" data-gact="color" title="Colour">' : '') +
                '<button class="sht-btn small ghost" data-gedit="1" title="Change its devices or name"><i class="fas fa-pen"></i> Edit</button>' +
                '<span class="grow"></span><span class="sht-sub">Target: <code>' + esc(n) + '</code></span></div>' +
                (presetSel ? '<div class="sht-row">' + presetSel + '</div>' : '') + '</div>';
        }).join('');
    }
    // New group / Edit group: a name and a checklist of devices.
    function editGroup(groupName) {
        var editing = !!groupName;
        var h = '<h3>' + (editing ? 'Edit group' : 'New group') + '</h3>';
        h += '<div class="sht-field"><label>Name (also the target in FPP commands)</label><input type="text" id="shtGrName" value="' + esc(groupName || '') + '" placeholder="e.g. Porch, Christmas trees"></div>';
        h += '<div class="sht-field"><label>Devices <span id="shtGrCount"></span></label><input type="text" id="shtGrSearch" placeholder="Search name, IP, brand"></div>';
        h += '<div class="sht-picklist" id="shtGrList"></div>';
        h += '<div class="sht-row">' + (editing ? '<button class="sht-btn ghost" id="shtGrDelete" style="color:var(--sht-bad)"><i class="fas fa-trash"></i> Delete group</button>' : '') +
             '<span class="grow"></span><button class="sht-btn ghost" id="shtGrCancel">Cancel</button><button class="sht-btn primary" id="shtGrSave">Save</button></div>';
        openModal(h);
        $('shtDialog').classList.add('wide');
        var picked = {};
        state.devices.forEach(function (d) { if (editing && d.group === groupName) { picked[d.id] = true; } });
        var devs = state.devices.slice().sort(function (a, c) { return (a.name || a.ip).localeCompare(c.name || c.ip); });
        function count() {
            var n = Object.keys(picked).filter(function (k) { return picked[k]; }).length;
            $('shtGrCount').textContent = '(' + n + ' ticked)';
        }
        function list() {
            var q = $('shtGrSearch').value.trim().toLowerCase();
            $('shtGrList').innerHTML = devs.filter(function (d) {
                return !q || [d.name, d.ip, brandLabel(d.brand), d.model, d.group].join(' ').toLowerCase().indexOf(q) >= 0;
            }).map(function (d) {
                var other = d.group && d.group !== groupName ? ' &middot; now in ' + esc(d.group) : '';
                return '<label><input type="checkbox" data-gid="' + esc(d.id) + '"' + (picked[d.id] ? ' checked' : '') + '>' +
                    '<span class="grow"><span class="sht-name" style="font-size:14px">' + esc(d.name || d.ip) + '</span>' +
                    '<span class="sht-sub">' + esc(brandLabel(d.brand)) + ' &middot; ' + esc(kindLabel(d.kind)) + ' &middot; ' + esc(d.ip) + other + '</span></span></label>';
            }).join('') || '<div class="sht-empty">Nothing matches.</div>';
            count();
        }
        list();
        $('shtGrSearch').oninput = list;
        $('shtGrList').onchange = function (ev) {
            var id = ev.target.getAttribute('data-gid');
            if (id) { picked[id] = ev.target.checked; count(); }
        };
        $('shtGrCancel').onclick = closeModal;
        if (editing) {
            $('shtGrDelete').onclick = function () {
                if (!confirm('Delete the group ' + groupName + '? Its devices stay; they just leave the group.')) { return; }
                api('/group', 'POST', { from: groupName, name: '', ids: [] }).then(function () { closeModal(); toast('Group deleted'); load(); });
            };
        }
        $('shtGrSave').onclick = function () {
            var name = $('shtGrName').value.trim();
            var ids = Object.keys(picked).filter(function (k) { return picked[k]; });
            if (!name) { toast('Give the group a name'); $('shtGrName').focus(); return; }
            if (!ids.length) { toast('Tick at least one device'); return; }
            var clash = state.devices.some(function (d) { return d.group && d.group.toLowerCase() === name.toLowerCase() && d.group !== groupName; });
            if (clash && !confirm('There is already a group called ' + name + '. Add these devices to it?')) { return; }
            api('/group', 'POST', { from: editing ? groupName : '', name: name, ids: ids }).then(function (r) {
                if (r.error) { toast(r.error); return; }
                closeModal();
                toast(editing ? 'Group saved' : 'Group ' + name + ' made');
                load();
            }).catch(function (e) { toast('Failed: ' + e.message); });
        };
        setTimeout(function () { $('shtGrName').focus(); }, 50);
    }
    $('shtNewGroup').addEventListener('click', function () { editGroup(''); });

    $('shtGroupGrid').addEventListener('click', function (ev) {
        var ed = ev.target.closest ? ev.target.closest('button[data-gedit]') : null;
        if (ed) { editGroup(ed.closest('[data-group]').getAttribute('data-group')); return; }
        var b = ev.target.closest ? ev.target.closest('button[data-gact]') : null;
        if (!b) { return; }
        var g = b.closest('[data-group]').getAttribute('data-group');
        api('/control', 'POST', { targets: g, action: b.getAttribute('data-gact') }).then(function (r) { toast(r.ok + ' of ' + r.total + ' done'); setTimeout(load, 300); });
    });
    $('shtGroupGrid').addEventListener('change', function (ev) {
        var t = ev.target;
        if (t.getAttribute('data-gact') === 'preset') {
            if (!t.value) { return; }
            var grp = t.closest('[data-group]').getAttribute('data-group');
            var ids = wledOf(state.devices.filter(function (d) { return d.group === grp; })).map(function (d) { return d.id; });
            control(ids, { action: 'preset', preset: t.value });
            t.value = '';
            return;
        }
        if (t.getAttribute('data-gact') !== 'color') { return; }
        var g = t.closest('[data-group]').getAttribute('data-group');
        var v = t.value;
        api('/control', 'POST', { targets: g, action: 'color', r: parseInt(v.substr(1, 2), 16), g: parseInt(v.substr(3, 2), 16), b: parseInt(v.substr(5, 2), 16), level: 100 })
            .then(function (r) { toast(r.ok + ' of ' + r.total + ' done'); });
    });

    // ---- xLights ------------------------------------------------------------
    function renderXlights() {
        $('shtFppHost').textContent = location.hostname;
        var show = state.devices.filter(function (d) { return d.owner === 'sequence'; });
        var need = 0;
        show.forEach(function (d) { need += d.channelCount; });
        var span = state.channelBase ? Math.max(0, state.endChannel - state.channelBase) : need;
        $('shtXlCount').textContent = Math.max(span, need) || 0;
        if (state.channelBase && document.activeElement !== $('shtBase')) { $('shtBase').value = state.channelBase; }
        $('shtBaseHint').textContent = state.channelBase ? 'Channels ' + state.channelBase + '–' + Math.max(state.channelBase, state.endChannel - 1) + ' are in use.' : 'Not set yet.';
        var notes = '';
        if (!show.length) {
            notes += '<div class="sht-note gold">No devices are in shows yet. Open a device\'s <i class="fas fa-ellipsis-h"></i> menu and choose <b>Shows</b>, or tick <b>Use in shows</b> when adding them.</div>';
        }
        var waiting = show.filter(function (d) { return !d.channelStart; }).length;
        if (waiting) {
            notes += '<div class="sht-note gold"><b>' + waiting + '</b> device(s) in shows have no channels yet: enter the start channel below.</div>';
        }
        if (state.overlaps && state.overlaps.length) {
            notes += '<div class="sht-note bad"><b>Overlapping channels</b> on ' + state.overlaps.length + ' devices. Edit them, or remove and add them again.</div>';
        }
        var fr = state.fppReads || {};
        if (fr.wantedCount) {
            var range = fr.wantedStart + '&ndash;' + (fr.wantedStart + fr.wantedCount - 1);
            if (fr.activeStart === fr.wantedStart && fr.activeCount === fr.wantedCount) {
                notes += '<div class="sht-note">FPP reads channels <b>' + range + '</b> from sequences for these devices.</div>';
            } else {
                notes += '<div class="sht-note gold"><b>Restart FPPD</b> (Status/Control &rarr; Restart FPPD) so it reads channels ' + range +
                         ' from sequences. Until then, sequences can&rsquo;t reach devices whose channels are past this FPP&rsquo;s other outputs.</div>';
            }
        }
        fetch('api/fppd/status').then(function (r) { return r.json(); }).then(function (s) {
            var on = !!s.channelInputsEnabled;
            $('shtXlStatus').innerHTML = notes + '<div class="sht-note' + (on ? '' : ' gold') + '">Channel Inputs on this FPP: <b>' + (on ? 'on' : 'off') + '</b>. ' +
                (on ? 'xLights can drive these devices live.' : 'Turn it on under <a href="channelinputs.php">Input/Output Setup &rarr; Channel Inputs</a> to drive them live from xLights.') + '</div>';
        }).catch(function () { $('shtXlStatus').innerHTML = notes; });
        var rows = show.slice().sort(function (a, b) { return (a.channelStart || 1e9) - (b.channelStart || 1e9); });
        $('shtChannelTable').innerHTML = rows.length ? '<table class="sht-table"><thead><tr><th>Channels</th><th>Device</th><th>Kind</th><th>Brand</th></tr></thead><tbody>' +
            rows.map(function (d) {
                return '<tr><td>' + (d.channelStart ? d.channelStart + (d.channelCount > 1 ? '–' + (d.channelStart + d.channelCount - 1) : '') : '<span style="color:var(--sht-gold)">waiting</span>') + '</td><td>' + esc(d.name || d.ip) + '</td><td>' + esc(kindLabel(d.kind)) + '</td><td>' + esc(brandLabel(d.brand)) + '</td></tr>';
            }).join('') + '</tbody></table>' : '';
    }
    $('shtBaseSave').addEventListener('click', function () {
        var v = parseInt($('shtBase').value, 10);
        if (!(v > 0)) { toast('Enter the start channel xLights shows for the controller'); return; }
        if (state.channelBase && v !== state.channelBase &&
            !confirm('Devices that already have channels keep them. Only devices without channels use the new start. Continue?')) { return; }
        api('/settings', 'POST', { channelBase: v }).then(function (d) { state = d; render(); toast('Saved'); });
    });

    // ---- settings -----------------------------------------------------------
    $('shtTapoSave').addEventListener('click', function () {
        var email = $('shtTapoEmail').value.trim(), pw = $('shtTapoPassword').value;
        if (!email || !pw) { $('shtTapoStatus').textContent = 'Enter both (the password is needed to make the hash).'; return; }
        $('shtTapoStatus').textContent = 'Saving…';
        var form = new URLSearchParams();
        form.set('email', email);
        form.set('password', pw);
        fetch('plugin.php?plugin=' + PLUGIN + '&page=tapo_account.php&nopage=1', { method: 'POST', body: form })
            .then(function (r) { if (!r.ok) { throw new Error('HTTP ' + r.status); } return api('/credentials', 'POST', {}); })
            .then(function () { $('shtTapoPassword').value = ''; $('shtTapoPassword').placeholder = 'Saved (enter to change)'; $('shtTapoStatus').textContent = 'Saved.'; })
            .catch(function (e) { $('shtTapoStatus').textContent = 'Save failed: ' + e.message; });
    });

    // ---- start ----------------------------------------------------------------
    // A link can open a tab directly: smarthome.php#discover, #xlights, ...
    var tabs = ['devices', 'discover', 'groups', 'xlights', 'settings'];
    var startTab = 'devices';
    try { startTab = localStorage.getItem('shtTab') || 'devices'; } catch (e) {}
    var fromHash = (location.hash || '').replace('#', '');
    if (tabs.indexOf(fromHash) >= 0) { startTab = fromHash; }
    if (tabs.indexOf(startTab) < 0) { startTab = 'devices'; }
    showTab(startTab);
    window.addEventListener('hashchange', function () {
        var h = (location.hash || '').replace('#', '');
        if (tabs.indexOf(h) >= 0) { showTab(h); }
    });
    load();
    setInterval(function () {
        var a = document.activeElement;
        var busy = a && a.closest && a.closest('#shtDeviceGrid, #shtFound, #shtGroupGrid') && (a.type === 'range' || a.type === 'color' || a.tagName === 'SELECT');
        if (!document.hidden && !$('shtModal').classList.contains('open') && !busy) { load(); }
    }, 10000);
})();
