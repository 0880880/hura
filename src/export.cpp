#include "export.hpp"
#include "parser.h"

#include "parse_data.h"

FunctionExport::FunctionExport(Module &mod,
                               const Parser::FunctionNode &fn_node) {
  if (auto *normal = fn_node.try_as<Parser::Function_normalNode>()) {
    is_public = normal->visibility().kind() == Parser::VisibilityKind::_PUBLIC;
    name = strings().intern(substr(mod, normal->name()));
    if (auto *ret =
            normal->returns().try_as<Parser::FunctionReturns_hasNode>()) {
      switch (ret->get().kind()) {
      case Parser::FunctionReturnPartsKind::TYPE:
        return_type = parse_type(mod, ret->get().type().get());
        break;
      case Parser::FunctionReturnPartsKind::TYPE_ERRORS: {
        return_type = parse_type(mod, ret->get().type_errors()._type());

        auto *errors = &ret->get().type_errors().errors();
        while (errors != nullptr) {
          if (errors->kind() == Parser::ErrorsKind::MORE) {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->more().error().error_code()))));
            errors = &errors->more().errors();
          } else {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->_error().get().error_code()))));
            errors = nullptr;
          }
        }
        break;
      }
      case Parser::FunctionReturnPartsKind::ERRORS: {
        auto *errors = &ret->get().errors().get();
        while (errors != nullptr) {
          if (errors->kind() == Parser::ErrorsKind::MORE) {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->more().error().error_code()))));
            errors = &errors->more().errors();
          } else {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->_error().get().error_code()))));
            errors = nullptr;
          }
          break;
        }
      }
      }
    }
    if (auto *params = normal->params().try_as<Parser::Params_hasNode>()) {
      auto *list = &params->get();
      while (list != nullptr) {
        if (auto *single = list->try_as<Parser::ParamList_singleNode>()) {
          if (auto *norm = single->get().try_as<Parser::Param_normalNode>()) {
            param_types.push_back(parse_type(mod, norm->type()));
            param_names.push_back(
                strings().intern(std::string(substr(mod, norm->name()))));
          } else {
            auto *vararg = &single->get().vararg();
            param_types.push_back(parse_type(mod, vararg->type()));
            param_names.push_back(
                strings().intern(std::string(substr(mod, vararg->name()))));
            is_vararg = true;
          }
          list = nullptr;
        } else {
          auto *more = &list->more();
          if (auto *norm = more->param().try_as<Parser::Param_normalNode>()) {
            param_types.push_back(parse_type(mod, norm->type()));
            param_names.push_back(
                strings().intern(std::string(substr(mod, norm->name()))));
          } else {
            // better error
            throw std::runtime_error("Vararg must be last param");
          }
          list = &more->list();
        }
      }
      std::reverse(param_types.begin(), param_types.end());
      std::reverse(param_names.begin(), param_names.end());
    }
  } else if (auto *with_mods =
                 fn_node.try_as<Parser::Function_with_modsNode>()) {
    is_public =
        with_mods->visibility().kind() == Parser::VisibilityKind::_PUBLIC;
    name = strings().intern(substr(mod, with_mods->name()));
    if (auto *ret =
            with_mods->returns().try_as<Parser::FunctionReturns_hasNode>()) {
      switch (ret->get().kind()) {
      case Parser::FunctionReturnPartsKind::TYPE:
        return_type = parse_type(mod, ret->get().type().get());
        break;
      case Parser::FunctionReturnPartsKind::TYPE_ERRORS: {
        return_type = parse_type(mod, ret->get().type_errors()._type());

        auto *errors = &ret->get().type_errors().errors();
        while (errors != nullptr) {
          if (errors->kind() == Parser::ErrorsKind::MORE) {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->more().error().error_code()))));
            errors = &errors->more().errors();
          } else {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->_error().get().error_code()))));
            errors = nullptr;
          }
        }
        break;
      }
      case Parser::FunctionReturnPartsKind::ERRORS: {
        auto *errors = &ret->get().errors().get();
        while (errors != nullptr) {
          if (errors->kind() == Parser::ErrorsKind::MORE) {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->more().error().error_code()))));
            errors = &errors->more().errors();
          } else {
            return_errors.push_back(strings().intern(
                std::string(substr(mod, errors->_error().get().error_code()))));
            errors = nullptr;
          }
          break;
        }
      }
      }
    }
    if (auto *params = with_mods->params().try_as<Parser::Params_hasNode>()) {
      auto *list = &params->get();
      while (list != nullptr) {
        if (auto *single = list->try_as<Parser::ParamList_singleNode>()) {
          if (auto *norm = single->get().try_as<Parser::Param_normalNode>()) {
            param_types.push_back(parse_type(mod, norm->type()));
            param_names.push_back(
                strings().intern(std::string(substr(mod, norm->name()))));
          } else {
            auto *vararg = &single->get().vararg();
            param_types.push_back(parse_type(mod, vararg->type()));
            param_names.push_back(
                strings().intern(std::string(substr(mod, vararg->name()))));
            is_vararg = true;
          }
          list = nullptr;
        } else {
          auto *more = &list->more();
          if (auto *norm = more->param().try_as<Parser::Param_normalNode>()) {
            param_types.push_back(parse_type(mod, norm->type()));
            param_names.push_back(
                strings().intern(std::string(substr(mod, norm->name()))));
          } else {
            // better error
            throw std::runtime_error("Vararg must be last param");
          }
          list = &more->list();
        }
      }
      std::reverse(param_types.begin(), param_types.end());
      std::reverse(param_names.begin(), param_names.end());
    }
  }
}
