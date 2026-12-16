function t(n, f) { try { console.log(n, JSON.stringify(f())); } catch (e) { console.log(n, 'threw', e.name, e.message); } }
t('class method this prim (expect "number")', function () { class A { m(){ return typeof this } } return A.prototype.m.call(5); });
t('class method undeclared (expect ReferenceError)', function () { class A { m(){ undeclared_zz1 = 1 } } try { new A().m() } catch (e) { return e.name } return typeof undeclared_zz1; });
t('class getter strict', function () { class A { get g(){ return typeof this } static s(){ return (function(){ return typeof this })() } } return [Object.getOwnPropertyDescriptor(A.prototype,'g').get.call(1), A.s()]; });
t('class static block strict', function () { var r; class A { static { r = (function(){ return this })() } } return r === undefined; });
t('class field initializer strict', function () { class A { x = (function(){ return this === undefined })() } return new A().x; });
t('obj method sloppy (expect "object")', function () { var o = { m(){ return typeof this } }; return o.m.call(5); });
t('class extends expr strict', function () { var r; class A extends (r = (function(){ return this === undefined })(), Object) {} return r; });
t('class computed key strict', function () { var r; class A { [(r = (function(){ return this === undefined })(), 'k')](){} } return r; });
t('arguments in class method not mapped', function () { class A { m(a){ a = 2; return arguments[0] } } return new A().m(1); });
t('delete unqualified in class (SyntaxError)', function () { try { (0,eval)("class A { m(){ var x; delete x } }"); } catch (e) { return e.name } return 'no'; });
