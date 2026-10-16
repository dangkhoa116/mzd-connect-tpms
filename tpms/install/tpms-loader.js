/* tpms-loader: TPMS add-on for Mazda Connect (dangkhoa116, MIT License).
 * Installed as /data/integration/developer_mode_GuiConfig.js by tpms-install.sh.
 * /jci/gui/index.html loads that file if it exists, so the add-on needs no
 * change to any HMI file. Delete this file (or run tpms-rollback.sh) and
 * reboot to take the add-on off the screen.
 */
var TPMS_BASE = "../../data_persist/tpms/hmi/";
var TPMS_DATA = "../../tmp/tpms/data.json";
document.write('<script src="' + TPMS_BASE + 'tpms.js" type="text/javascript"><\/script>');
