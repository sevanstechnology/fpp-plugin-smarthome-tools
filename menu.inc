<?php

# $menuEntries is an array of menu entries for this plugin
# text - menu entry text
# type - status/content/output/help (main menu area)
# page - PHP file to display for this menu item
# wrap - 0/1 to hide or display the FPP header, menu, and footer on this page.

# The Hepta mark shown before each label: a heptagon with a play triangle. The
# triangle takes the menu's text colour, so it reads on light and dark themes.
$shtMenuIcon = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100" width="16" height="16" aria-hidden="true" '
	. 'style="vertical-align:-3px;margin-right:6px;flex:none">'
	. '<polygon points="50,4 85.96,21.32 94.85,60.24 69.96,91.45 30.04,91.45 5.15,60.24 14.04,21.32" fill="none" stroke="#7C5CFF" stroke-width="9" stroke-linejoin="round"/>'
	. '<polygon points="41,32 41,68 69,50" fill="currentColor" stroke="currentColor" stroke-width="4" stroke-linejoin="round"/></svg>';

$menuEntries = Array(
	Array('text' => $shtMenuIcon . 'Smart Home Tools', 'type' => 'output', 'page' => 'smarthome.php', 'wrap' => 1),
	Array('text' => $shtMenuIcon . 'Smart Home Tools', 'type' => 'status', 'page' => 'smarthome.php', 'wrap' => 1),
	Array('text' => $shtMenuIcon . 'Smart Home Tools', 'type' => 'help', 'page' => 'help/help.php', 'wrap' => 1),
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
