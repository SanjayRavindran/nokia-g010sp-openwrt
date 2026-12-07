// Extracts valid() from identity.js and prints "field<TAB>value<TAB>0|1" for a case table.
var fs = require('fs'), src = fs.readFileSync(process.argv[2], 'utf8');
var start = src.indexOf('var PRINT'), end = src.indexOf('function factoryText');
var code = src.slice(start, src.indexOf('/* name, label')) + src.slice(src.indexOf('function bounded'), end);
var valid = new Function(code + '; return valid;')();
var cases = {
 serial: ['ABCD12345678','abcd1234abcd','ABC12345678','ABCD1234567G','ABCD123456789'],
 ploam_password: ['1234567890','12345678901','31323334353637383930','3132333435363738393','0x31 0x32 0x33 0x34 0x35 0x36 0x37 0x38 0x39 0x30','0x31 0x32','a b'],
 registration_id: ['x','a'.repeat(36),'a'.repeat(37),'ab'.repeat(36)],
 vendor_id: ['ABCD','ZM','Z','ABC','ABCDE'],
 hw_version: ['HW-1','a'.repeat(14),'a'.repeat(15)],
 equipment_id: ['a'.repeat(20),'a'.repeat(21),'EXAMPLE-STICK'],
 omcc_version: ['a0','0xA0','0x','a','a00','g1'],
 sw_version0: ['IMG0','a'.repeat(15)], sw_version1: ['IMG1'],
 sw_active: ['0','1','2','01'], sw_committed: ['1','x'],
 mac_host: ['02:00:00:00:02:10','02-00-00-00-02-10','02:00:00:00:02','01:00:5e:00:00:01','ff:ff:ff:ff:ff:ff','00:00:00:00:00:00','33:33:00:00:00:01','00:00:00:00:00:01'],
 mac_lct: ['AA:bb:cc:dd:ee:ff','AB:bb:cc:dd:ee:ff','03:00:00:00:00:10','FE:FF:FF:FF:FF:FF']
};
for (var f in cases) cases[f].forEach(function(v){ console.log(f + '\t' + v + '\t' + (valid(f, v) ? 1 : 0)); });
