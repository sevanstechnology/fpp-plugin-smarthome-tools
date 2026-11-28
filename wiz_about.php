  <div style="margin:0 auto;"> <br />
    <fieldset style="padding: 10px; border: 2px solid #000;">
      <legend>WiZ</legend>
      <div style="overflow: hidden; padding: 10px;">
        <p>Controls WiZ bulbs, strips and plugs on the local network (UDP port 38899), from sequences and from FPP commands. No cloud.</p>
        <p>Part of Smart Home Tools; the design follows <a href='https://github.com/computergeek1507/fpp-plugin-tplink' target='_blank'>fpp-plugin-tplink</a> by Scott Hanson (computergeek1507).</p>
        <a href='https://github.com/sevanstechnology/fpp-plugin-smarthome-tools' target='_blank'>Git Repository</a><br>
        <a href='https://github.com/sevanstechnology/fpp-plugin-smarthome-tools/issues' target='_blank'>Bug Reporter</a><br>
      </div>
    </fieldset>
    <br />
    <fieldset style="padding: 10px; border: 2px solid #000;">
      <legend>WiZ Discovery</legend>
      <div style="overflow: hidden; padding: 10px;">
        <p>
          <label><input type='checkbox' id='wizSweep' /> Scan addresses one by one</label>
          &nbsp; Also scan: <input type='text' id='wizRange' size='36' placeholder='e.g. 192.168.20.0/24, 10.0.0.20-80' />
        </p>
        <p><small>Tick the scan when devices are missing: mesh Wi-Fi and some access points drop broadcasts, and a router never passes them to another subnet or VLAN. It probes each address of this FPP's own networks (and any range you enter).</small></p>
        <input type='button' id='wizDiscoverButton' class='buttons genericButton' value='Run Discovery' onclick='WizRunDiscovery();' />
        <span id='wizDiscoverStatus'></span>
        <div id='wizDiscoverResults' style='margin-top: 10px;'></div>
<script>
(function () {
    try {
        $('#wizSweep').prop('checked', localStorage.getItem('wizSweep') == '1');
        $('#wizRange').val(localStorage.getItem('wizRange') || '');
    } catch (e) {}
})();

function WizRunDiscovery() {
    var sweep = $('#wizSweep').is(':checked');
    var range = $('#wizRange').val().trim();
    try {
        localStorage.setItem('wizSweep', sweep ? '1' : '0');
        localStorage.setItem('wizRange', range);
    } catch (e) {}
    $('#wizDiscoverButton').prop('disabled', true);
    $('#wizDiscoverStatus').text(sweep || range != '' ? 'Searching and scanning addresses...' : 'Searching...');
    $.ajax({
        url: 'plugin.php?plugin=fpp-plugin-smarthome-tools&page=wiz_discover_results.php&nopage=1',
        data: { sweep: sweep ? 1 : 0, range: range },
        cache: false,
        timeout: 60000
    }).done(function (html) {
        $('#wizDiscoverResults').html(html);
        $('#wizDiscoverStatus').text('');
    }).fail(function (xhr, status) {
        $('#wizDiscoverStatus').text('Discovery failed (' + (xhr.status || status) + ').');
    }).always(function () {
        $('#wizDiscoverButton').prop('disabled', false);
    });
}

function WizIdentify(button) {
    $(button).prop('disabled', true).val('Blinking...');
    $.post('plugin.php?plugin=fpp-plugin-smarthome-tools&page=wiz_identify.php&nopage=1', { ip: $(button).attr('data-ip') })
        .done(function () { $(button).val('Identify'); })
        .fail(function () { $(button).val('No answer'); })
        .always(function () { $(button).prop('disabled', false); });
}

// Reads plugin.wiz.json fresh (so entries added meanwhile on the Config page
// are kept), lets `change` edit it, and saves it as the Config page does.
var WizEditQueue = $.Deferred().resolve().promise();
function WizEditConfig(change, done) {
    // Edits run one after another, each on what the previous one saved, so
    // two quick clicks can't both read the old file and undo each other.
    WizEditQueue = WizEditQueue.then(function () {
        var finished = $.Deferred();
        var end = function (ok) { done(ok); finished.resolve(); };
        var save = function (config) {
            if (!Array.isArray(config)) {
                config = [];
            }
            change(config);
            $.ajax({
                type: 'POST',
                url: 'api/configfile/plugin.wiz.json',
                data: JSON.stringify(config),
                processData: false,
                contentType: 'application/json',
                success: function () { SetRestartFlag(2); end(true); },
                error: function () { end(false); }
            });
        };
        $.ajax({ url: 'api/configfile/plugin.wiz.json', dataType: 'json', cache: false })
            .done(save)
            .fail(function (xhr) {
                if (xhr.status == 404) {
                    save([]);
                } else {
                    end(false);
                }
            });
        return finished.promise();
    });
}

function WizMac(mac) {
    var hex = String(mac || '').replace(/[^0-9a-f]/gi, '').toUpperCase();
    return hex.length == 12 ? hex : '';
}

function WizButtonDone(button, doneText) {
    return function (ok) {
        if (ok) {
            $(button).siblings('.wizNewName').remove();
            $(button).replaceWith(doneText);
        } else {
            $(button).prop('disabled', false).val('Failed - retry');
        }
    };
}

function WizAddDiscoveredDevice(button) {
    var entry = JSON.parse($(button).attr('data-entry'));
    entry.name = $(button).siblings('.wizNewName').val().trim();
    $(button).prop('disabled', true).val('Adding...');
    WizEditConfig(function (config) {
        if (!config.some(function (c) { return c.ip == entry.ip; })) {
            config.push(entry);
        }
    }, WizButtonDone(button, 'Added'));
}

function WizUpdateMovedDevice(button) {
    var mac = WizMac($(button).attr('data-mac'));
    var ip = $(button).attr('data-ip');
    $(button).prop('disabled', true).val('Updating...');
    WizEditConfig(function (config) {
        config.forEach(function (c) {
            if (mac != '' && WizMac(c.mac) == mac) {
                c.ip = ip;
            }
        });
    }, WizButtonDone(button, 'Updated to ' + ip));
}

function WizLearnMacs(button) {
    var learn = JSON.parse($(button).attr('data-learn'));
    $(button).prop('disabled', true).val('Saving...');
    WizEditConfig(function (config) {
        learn.forEach(function (l) {
            config.forEach(function (c) {
                if (c.ip == l.ip && WizMac(c.mac) == '') {
                    c.mac = l.mac;
                }
            });
        });
    }, WizButtonDone(button, 'Saved'));
}
</script>
      </div>
    </fieldset>
  </div>
