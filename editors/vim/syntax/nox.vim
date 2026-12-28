" Vim syntax file
" Language: Nox
" URL: https://github.com/Aerobird98/nox

if exists("b:current_syntax")
  finish
endif

syn case match

syn keyword noxConditional if else match
syn keyword noxRepeat for
syn keyword noxStatement break continue return yield try defer
syn keyword noxInclude import as
syn keyword noxDeclaration var def
syn keyword noxOperatorWord and or not in is
syn keyword noxBoolean true false
syn keyword noxConstant nil
syn keyword noxSelf self
syn keyword noxBuiltin print read error range type str num assert fiber clone same
syn keyword noxModule math string list map gc time utf8 json serial debug io os

" The name after fun and class.
syn keyword noxDeclaration fun nextgroup=noxFunctionName skipwhite
syn keyword noxDeclaration class nextgroup=noxClassName skipwhite
syn match noxFunctionName "\h\w*" contained
syn match noxClassName "\h\w*" contained

syn match noxNumber "\<\d\+\%(\.\d\+\)\=\%([eE][+-]\=\d\+\)\=\>"
syn match noxNumber "\<0[xX]\x\+\>"
syn match noxNumber "\<0[bB][01]\+\>"

syn match noxOperator "->\|\.\.\|[-+*/%\\=<>!&|^~#]"

" Strings, their escapes and the code inside %( ).
syn match noxEscape "\\\%(x\x\{2}\|u{\x\{1,6}}\|.\)" contained
syn region noxParens start="(" end=")" transparent
syn region noxInterpolation matchgroup=noxInterpolationMark start="%(" end=")" contained contains=TOP
syn region noxString start=+"+ skip=+\\.+ end=+"+ contains=noxEscape,noxInterpolation,@Spell

" Comments; block comments nest.
syn keyword noxTodo TODO FIXME XXX NOTE contained
syn match noxComment "//.*$" contains=noxTodo,@Spell
syn region noxBlockComment start="/\*" end="\*/" contains=noxBlockComment,noxTodo,@Spell

syn sync minlines=200

hi def link noxConditional Conditional
hi def link noxRepeat Repeat
hi def link noxStatement Statement
hi def link noxInclude Include
hi def link noxDeclaration Keyword
hi def link noxOperatorWord Operator
hi def link noxOperator Operator
hi def link noxBoolean Boolean
hi def link noxConstant Constant
hi def link noxSelf Identifier
hi def link noxBuiltin Function
hi def link noxModule Type
hi def link noxFunctionName Function
hi def link noxClassName Type
hi def link noxNumber Number
hi def link noxString String
hi def link noxEscape SpecialChar
hi def link noxInterpolationMark Special
hi def link noxComment Comment
hi def link noxBlockComment Comment
hi def link noxTodo Todo

setlocal commentstring=//\ %s
setlocal comments=s1:/*,mb:*,ex:*/,://

let b:current_syntax = "nox"
