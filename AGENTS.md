# AGENT 守则

- 使用最新的 C++26 , 因此部分知识你最好还是翻看源码或者找文档
- Modern C++ 范式
- 目前还不使用 Modules
- 所有宏定义都必须记录在 FLAGS.md 里,且常规自定义的宏必须是 FLAG 指导编译而不是玩弄编译器复杂文法
- 勤Commit
- 小函数放头文件 inline, 不依赖模板的长函数放实现里面

## Goal
制作一个游戏引擎,也许不是最好,但是绝对最棒的...... 会尝试应用我的各种实验性项目思想.

## Current Toolchains
- GCC 16.2
- C++ 26
- XMake
- Vulkan
- (Opt) Android + Java/Kotlin

## Recommended 
- gtest for testing

## Folders
- include 所有头文件
- modules 每个模块具体的实现文件
- thirdparty 第三方仓库,这个一般是 submodule, 正常依赖需求使用 xmake 足矣
- licenses 使用到的主要依赖的license文件,比如 toml++.txt  rapidjson.txt
- xmake 具体的xmake文件
- examples 例子程序
- tests 测试程序
