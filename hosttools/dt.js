var s = Date.now();
var o = 20;
var i = new Date(s + 6e4*o);
print("s="+s);
print("i.getTime()="+i.getTime());
print("i - Date.now() = " + (i - Date.now()));
print("tzoff=" + new Date().getTimezoneOffset());
