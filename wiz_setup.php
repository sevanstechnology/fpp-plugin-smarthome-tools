<?
function wizReadConfig() {
    global $settings;
    $cfgFile = $settings['configDirectory'] . "/plugin.wiz.json";
    if (file_exists($cfgFile)) {
        $json = json_decode(file_get_contents($cfgFile), true);
        if (is_array($json)) {
            return $json;
        }
    }
    return array();
}
$wizConfig = wizReadConfig();
?>

<div id="global" class="settings">
<fieldset>
<legend>FPP WiZ Config</legend>

<p>Find devices and add them from <b>Smart Home - WiZ Discovery &rarr; Run Discovery</b>, or add them here by IP.</p>

<script>
var wizConfig = <? echo json_encode($wizConfig, JSON_PRETTY_PRINT); ?>;

function WizTypeOptions(type) {
    var types = [['rgb', 'WiZ RGB Light (3 channels)'], ['white', 'WiZ White Light (1 channel)'], ['switch', 'WiZ Plug (1 channel)']];
    var html = '';
    types.forEach(function (t) {
        html += "<option value='" + t[0] + "'" + (t[0] == type ? " selected" : "") + ">" + t[1] + "</option>";
    });
    return html;
}

function AddWizItem(type) {
    var id = $("#wizTableBody > tr").length + 1;
    var html = "<tr class='fppTableRow" + (id % 2 != 0 ? " oddRow" : "") + "'>";
    html += "<td class='colNumber rowNumber'>" + id + ".</td>";
    html += "<td><input type='text' size='15' maxlength='15' class='ipaddress' /><input type='hidden' class='macaddress' value='' /></td>";
    html += "<td><input type='text' size='18' maxlength='64' class='devname' placeholder='(optional)' /></td>";
    html += "<td><input type='number' value='0' min='0' max='10000000' class='startchan' /></td>";
    html += "<td><select class='devicetype'>" + WizTypeOptions(type) + "</select></td>";
    html += "<td><input type='number' value='0' min='0' max='6500' step='100' class='kelvin' title='Colour temperature for a White Light (2200-6500 K; 0 leaves the bulb as it is)' /></td>";
    html += "</tr>";
    $("#wizTableBody").append(html);
    var row = $('#wizTableBody > tr').last();
    WizShowKelvin(row);
    $('#wizTableBody > tr').removeClass('selectedEntry');
    DisableButtonClass('deleteEventButton');
    return row;
}

function WizShowKelvin(row) {
    row.find('.kelvin').toggle(row.find('.devicetype').val() == 'white');
}

function SaveWizItems() {
    var config = [];
    $("#wizTableBody > tr").each(function () {
        var ip = $(this).find('.ipaddress').val().trim();
        if (ip == '') {
            return;
        }
        config.push({
            "ip": ip,
            "name": $(this).find('.devname').val().trim(),
            "mac": $(this).find('.macaddress').val(),
            "startchannel": parseInt($(this).find('.startchan').val(), 10) || 0,
            "devicetype": $(this).find('.devicetype').val(),
            "kelvin": parseInt($(this).find('.kelvin').val(), 10) || 0
        });
    });
    $.ajax({
        type: "POST",
        url: 'api/configfile/plugin.wiz.json',
        dataType: 'json',
        data: JSON.stringify(config),
        processData: false,
        contentType: 'application/json',
        success: function () { SetRestartFlag(2); }
    });
}

function RenumberWizRows() {
    var id = 1;
    $('#wizTableBody > tr').each(function () {
        $(this).find('.rowNumber').html('' + id++ + '.');
        $(this).toggleClass('oddRow', id % 2 == 0);
    });
}

function RemoveWizItem() {
    $('#wizTableBody').find('.selectedEntry').remove();
    RenumberWizRows();
    DisableButtonClass('deleteEventButton');
}

$(document).ready(function () {
    $('#wizTableBody').sortable({
        update: function () { RenumberWizRows(); },
        item: '> tr',
        scroll: true
    }).disableSelection();
    $('#wizTableBody').on('mousedown', 'tr', function () {
        $('#wizTableBody tr').removeClass('selectedEntry');
        $(this).addClass('selectedEntry');
        EnableButtonClass('deleteEventButton');
    });
    $('#wizTableBody').on('change', '.devicetype', function () {
        WizShowKelvin($(this).closest('tr'));
    });
});
</script>

<table border=0>
<tr><td colspan='2'>
    <input type="button" value="Save" class="buttons genericButton" onclick="SaveWizItems();">
    <input type="button" value="Add" class="buttons genericButton" onclick="AddWizItem('rgb');">
    <input type="button" value="Delete" class="deleteEventButton disableButtons genericButton" onclick="RemoveWizItem();">
</td></tr>
</table>

<div class='fppTableWrapper fppTableWrapperAsTable'>
<div class='fppTableContents'>
<table class="fppSelectableRowTable" id="wizTable" width='100%'>
<thead><tr class="fppTableHeader"><th>#</th><th>IP</th><th>Name</th><th>Start Chan</th><th>Device Type</th><th>Kelvin</th></tr></thead>
<tbody id='wizTableBody'>
</tbody>
</table>
</div>
</div>

<div>
<p><b>Channels:</b> an RGB Light takes 3 channels (red, green, blue) from its start channel; a White Light takes 1 (brightness, at its Kelvin setting); a Plug takes 1 (127 or more is on). Leave the start channel at 0 for devices you only control with commands.</p>
<p><b>Commands</b> (WiZ Set Light RGB, White, Scene, Off, Set Switch, Toggle Switch, and the All Lights/All Switches ones) take IP addresses or the names given here, comma separated.</p>
<p>The plugin keeps each device's MAC address. When a device stops answering, the plugin looks for that MAC on the network and follows it to its new IP, and saves the new IP here.</p>
</div>
</fieldset>
</div>

<script>
$.each(wizConfig, function (key, val) {
    var row = AddWizItem(val["devicetype"] || 'rgb');
    row.find('.ipaddress').val(val["ip"] || '');
    row.find('.macaddress').val(val["mac"] || '');
    row.find('.devname').val(val["name"] || '');
    row.find('.startchan').val(val["startchannel"] || 0);
    row.find('.kelvin').val(val["kelvin"] || 0);
});
</script>
