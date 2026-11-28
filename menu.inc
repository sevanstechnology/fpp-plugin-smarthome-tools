<?php

# $menuEntries is an array of menu entries for this plugin
# text - menu entry text
# type - status/content/output/help (main menu area)
# page - PHP file to display for this menu item
# wrap - 0/1 to hide or display the FPP header, menu, and footer on this page.

$menuEntries = Array(
	Array('text' => 'Smart Home - TP-Link/Kasa/Tapo', 'type' => 'output', 'page' => 'tplink_setup.php', 'wrap' => 1),
	Array('text' => 'Smart Home - WiZ', 'type' => 'output', 'page' => 'wiz_setup.php', 'wrap' => 1),
	Array('text' => 'Smart Home - TP-Link Discovery', 'type' => 'help', 'page' => 'tplink_about.php', 'wrap' => 1),
	Array('text' => 'Smart Home - WiZ Discovery', 'type' => 'help', 'page' => 'wiz_about.php', 'wrap' => 1),
);

##############################################################################
# Display the menu entries for this plugin.
#
# It is expected that two variables are already set:
# $plugin - contains the name of the current plugin directory/repoName
# $menu - contains the name of the menu section/type
foreach ($menuEntries as $entry)
{
	if ($entry['type'] != $menu)
		continue;

	if (preg_match('/^http.?:\/\//', $entry['page']))
	{
		printf("<li><a href='%s' target='_blank'>%s</a></li>\n",
			$entry['page'], $entry['text']);
	}
	else
	{
		$nopage = '';
		if (isset($entry['wrap']) && ($entry['wrap'] == 0))
			$nopage = '&nopage=1';

		printf("<li><a href='plugin.php?plugin=%s&page=%s%s'>%s</a></li>\n",
			$plugin, $entry['page'], $nopage, $entry['text']);
	}
}
?>
