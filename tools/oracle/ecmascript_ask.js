// The browser engines' side of ecmascript_diff.py, under node, jsc or
// SpiderMonkey's js. The protocol is gchron_ecmascript.c's.
//
// Copyright 2026 by Corey Pennycuff

function unhex(hex) {
  var bytes = [];
  for (var i = 0; i < hex.length; i += 2) {
    bytes.push("%" + hex.substr(i, 2));
  }
  return decodeURIComponent(bytes.join(""));
}

function bare(text) {
  return text.replace(/ \(.*\)$/, "");
}

function answer(line) {
  if (line.charAt(0) === "p") {
    var value = Date.parse(unhex(line.slice(2)));
    return value !== value ? "NaN" : String(value);
  }
  var date = new Date(Number(line.slice(2)));
  return [date.toISOString(), bare(date.toString()), date.toDateString(),
    bare(date.toTimeString()), date.toUTCString()].join("\t");
}

if (typeof process !== "undefined") {
  process.stdout.write(require("fs").readFileSync(0, "utf8").split("\n")
    .filter(function (line) { return line !== ""; }).map(answer).join("\n")
    + "\n");
} else {
  var line;
  while ((line = readline()) !== null && line !== undefined && line !== "") {
    print(answer(line));
  }
}
