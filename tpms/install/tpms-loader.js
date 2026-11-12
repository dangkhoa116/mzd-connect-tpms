/* tpms-loader begin: TPMS add-on for Mazda Connect (dangkhoa116, all rights reserved).
 * tpms-install.sh puts this block into /data/integration/developer_mode_GuiConfig.js,
 * which /jci/gui/index.html loads if it exists, so the add-on needs no change
 * to any HMI file. Other add-ons keep their own blocks in the same file:
 * tpms-install.sh and tpms-rollback.sh touch only this block, so remove it
 * with tpms-rollback.sh and reboot to take the add-on off the screen.
 */
var TPMS_BASE = "../../data_persist/tpms/hmi/";
var TPMS_DATA = "../../tmp/tpms/data.json";
document.write('<script src="' + TPMS_BASE + 'tpms.js" type="text/javascript"><\/script>');
/* tpms-loader end */
