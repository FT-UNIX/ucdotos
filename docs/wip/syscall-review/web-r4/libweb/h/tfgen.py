import random, sys
seed=int(sys.argv[1]); cnt=int(sys.argv[2]); random.seed(seed)
T=['<select>','</select>','<button>','</button>','<selectedcontent>','</selectedcontent>','<option selected>','<option>','</option>','<optgroup>',
 '<i>','</i>','<b>','</b>','<a>','</a>','<nobr>','</nobr>','<div>','</div>','<span>','</span>','<p>','</p>','x',' ','<table>','</table>','<tr>','<td>','</td>','<th>',
 '<caption>','</caption>','<tbody>','<template>','</template>','<frameset>','<frame>','<body>','</body>','<html>','<head>','<noscript>','</noscript>',
 '<svg>','</svg>','<math>','<mi>','<foreignObject>','<desc>','<title>','</title>','<li>','<dd>','<h1>','</h1>','<form>','</form>','<input>','<hr>',
 '<textarea>','<plaintext>','<xmp>','<script>','</script>','<style>','<iframe>','<object>','</object>','<marquee>','<applet>','<ruby>','<rt>','<rb>',
 '<font color=1>','<em>','</em>','<u id=1>','<s>','<code>','</code>','<colgroup>','<col>','<keygen>','<image>','<isindex>','<br>','</br>','</p>','<!--c-->','&amp;','&notin;','&#0;','\0','<datalist>','<hgroup>','<main>','<search>']
out=[]
for _ in range(cnt):
  n=random.randint(1,60)
  out.append(''.join(random.choice(T) for _ in range(n)))
sys.stdout.write('\0'.join(out))
